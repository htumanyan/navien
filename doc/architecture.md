# Component Architecture

How the main classes in [`esphome/components/navien`](../esphome/components/navien)
fit together, from Home Assistant entities down to the RS-485 wire. For the bytes
themselves see [protocol_data_flow.md](protocol_data_flow.md) and
[payload.md](payload.md).

## Class diagram

Only the members that matter for the relationships are shown.

```mermaid
classDiagram
  direction TB

  class Navien {
    +loop()
    +update()
    #on_water(water, src)
    #on_gas(gas, src)
  }
  class NavienBase {
    #NavienLink* navien_link
    #NavienCommand* command
    +setup()
    +send_turn_on_cmd() bool
    +send_dhw_set_temp_cmd(temp) bool
    +send_hot_button_cmd() bool
  }
  class NavienDevice {
    #NAVIEN_STATE state
    #uint8_t src
    +on_water(water, src)
    +on_gas(gas, src)
    +on_error()
  }
  class NavienLinkVisitorI {
    <<interface>>
    +on_water(water, src)
    +on_gas(gas, src)
    +on_error()
  }
  class NavienLink {
    #NavienBus bus
    #NavienCommand control_command
    #NavienLinkVisitorI* visitors[16]
    +get_instance(uart) NavienLink
    +add_visitor(visitor, src)
    +receive()
    +command() NavienCommand
    +command_sys_type() uint8_t
    #send_presence(bus)
  }
  class NavienCommand {
    -uint8_t packet[19]
    -uint8_t attempts
    -uint8_t hot_button_attempts
    +set_power(on)
    +set_dhw_temperature(celsius) bool
    +set_recirculation(on)
    +press_hot_button()
    +on_water(water)
    +on_gas(gas)
    +send(bus, sys_type) bool
    +clear()
  }
  class NavienBusVisitorI {
    <<interface>>
    +on_packet(packet)
    +on_error()
    +on_cmd(bus)
  }
  class NavienBusI {
    <<interface>>
    +send(buffer, len)
    +send_raw(buffer, len)
  }
  class NavienBus {
    #NavienUartI* uart
    #NavienBusVisitorI* visitor
    +receive()
    +get_current_time() uint32_t
    #checksum(buffer, len, seed) uint8_t
  }
  class NavienUartI {
    <<interface>>
    +get_current_time() uint32_t
    +available() int
    +peek_byte(byte)
    +read_byte(byte)
    +read_array(data, len) bool
    +write_array(data, len)
  }
  class NavienEspUartAdapter {
    +set_uart(uart)
  }

  NavienBase <|-- Navien
  NavienDevice <|-- NavienBase
  NavienLinkVisitorI <|.. NavienDevice
  NavienBase --> NavienLink : uses
  NavienBase --> NavienCommand : calls setters, primary unit only
  NavienLink o-- "0..16" NavienLinkVisitorI : notifies
  NavienLink *-- NavienCommand : owns
  NavienLink *-- NavienBus : owns
  NavienBusVisitorI <|.. NavienLink
  NavienBus --> NavienBusVisitorI : notifies
  NavienBusI <|.. NavienBus
  NavienCommand ..> NavienBusI : sends through
  NavienBus --> NavienUartI : reads and writes
  NavienUartI <|.. NavienEspUartAdapter
```

A filled diamond means the object is a member and lives as long as its owner.
Everything else is a pointer or a reference to an object owned elsewhere.

## What each class is responsible for

| Class | Responsible for | Doesn't know about |
|---|---|---|
| `Navien` | ESPHome component for one unit: publishes sensors, tracks the connection, drives `receive()` | Frames, checksums, resending |
| `NavienBase` | Connecting to the link, and accepting or rejecting requests from entities | When or how often a command is sent |
| `NavienDevice` | Decoding the reports of one unit into `NAVIEN_STATE` | ESPHome, the link |
| `NavienLink` | Protocol: routes reports to the units, picks what to send and with which system type | ESPHome entities, UART |
| `NavienCommand` | The settings we want changed: builds the control packet, confirms it, counts attempts | Who asked, when the bus is free |
| `NavienBus` | Framing, checksums, and when it is our turn to transmit | What the packets mean |
| `NavienUartI` | Bytes and a clock. The only access to the platform | Packets |

### Navien, NavienBase and NavienDevice

These are three layers of one object, one per configured unit. In a cascade there
is a `Navien` for each unit, and all of them share one link. `src` is the unit's
index: a unit handles only reports whose source is `0x50 + src`.

Only the primary unit (`src` 0) does two things on behalf of all:

- its `loop()` calls `NavienLink::receive()`, which drives everything below;
- its `command` pointer is set, because control packets are addressed to `0x50`.
  Requests on other units are rejected with a warning.

Switches, buttons, numbers, climate and water heater entities call the
`send_*_cmd()` methods. Despite the name, these only record the request in
`NavienCommand`. They return `false` if it is rejected.

### NavienLink

A singleton, because there is one RS-485 bus. It has a `NavienBus` and implements
`NavienBusVisitorI` privately, so the bus can call it while nobody else can.
In turn it calls the units through `NavienLinkVisitorI`.

It also remembers two things about the bus: the system type the unit reports, and
whether another NaviLink is present, in which case it sends no presence packets.

### NavienCommand

There is one, and it is owned by the link. The settings are stored directly in the
19-byte control packet, where zero means "no change", so requests made together
travel together. Reports from the primary unit clear the settings they confirm.
See [Command Attempts](protocol_data_flow.md#command-attempts) for the rules.

It sends through `NavienBusI`, which offers only `send()` and `send_raw()`.

### NavienBus

Reads frames, verifies their checksum and hands them to its visitor. Once a valid
frame has been received and the bus has been quiet for 20 ms, it calls `on_cmd()`
once: that is our slot to transmit. `send()` adds the checksum, while `send_raw()`
is for packets that already have one. See [receive-framing.md](receive-framing.md).

### NavienUartI

The platform boundary. `NavienEspUartAdapter` in `navien.cpp` implements it with
ESPHome's `UARTComponent` and `millis()`. Code in `NavienDevice`, `NavienLink`,
`NavienCommand` and `NavienBus` must not call platform functions: `NavienLink` gets
the time from `NavienBus::get_current_time()`, which asks the UART. This is how
[`tests/run.sh`](../tests/run.sh) runs these classes on a computer with a simulated
UART and only ESPHome's logging stubbed out.

## A report arrives

```mermaid
sequenceDiagram
  participant N as Navien
  participant L as NavienLink
  participant C as NavienCommand
  participant B as NavienBus
  participant U as NavienUartI

  N->>L: receive(), from loop() of the primary unit
  L->>B: receive()
  B->>U: read_array()
  B->>B: verify checksum
  B->>L: on_packet(packet)
  L->>L: check length, note the system type
  opt from the primary unit
    L->>C: on_water() or on_gas()
    C->>C: clear confirmed settings
  end
  loop every registered unit
    L->>N: on_water() or on_gas()
    N->>N: ignore if src is not ours, else update the state
  end
```

Sensors are published by `update()` at the configured interval, or right away when
`real_time` is on. If reading or the checksum fails, `on_error()` takes the same
path from the bus through the link to every unit.

## A command is sent

```mermaid
sequenceDiagram
  participant E as Switch, climate, ...
  participant N as Navien
  participant L as NavienLink
  participant C as NavienCommand
  participant B as NavienBus
  participant U as NavienUartI

  E->>N: send_turn_on_cmd()
  N->>C: set_power(true)
  Note over C: stored in the packet, nothing is sent yet

  loop every transmit slot, about 200 ms apart
    N->>L: receive(), from loop() of the primary unit
    L->>B: receive()
    B->>B: valid frame received, then 20 ms of quiet
    B->>L: on_cmd(bus)
    L->>C: send(bus, sys_type)
    alt a setting is pending, or the final all-zero packet is due
      C->>C: count the attempt, set the system type
      C->>B: send(packet)
      B->>B: add the checksum
      B->>U: write_array()
      C-->>L: true
    else nothing to send
      C-->>L: false
      opt no other NaviLink on the bus
        L->>B: send_presence(): send_raw(presence packet)
        B->>U: write_array()
      end
    end
  end

  Note over L,B: a later report shows the new value
  B->>L: on_packet(packet)
  L->>C: on_water()
  C->>C: power confirmed, clear it from the packet
  Note over C: the next slot sends one all-zero packet, then presence resumes
```

The control packet repeats until the unit reports the new value, 20 attempts were
made, or the unit is disconnected. In the last case `Navien::update()` calls
`NavienCommand::clear()`.
