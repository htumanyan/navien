#  Checksum Algorithm

## Overview

The checksum algorithm initially appeared to be similar to CRC. After trying all known CRC values and implementations and failing to find a match to observed network traces I've pivoted to the hard way of reversing the assembly code and coding the algorithm in C/C++ based on inferred knowledge.

## Data Input
Notice that the checksum is generated across the whole packet, which includes the header and the data payload. Essentially, the validation code removes the very last byte that carries the checksum, computes the checksum on the remaining buffer and then compares the computation result to the removed byte. Similarly, the sender computes the checksum over the whole message that includes the header and data and then appends the computed checksum byte at the end.

## Seed Values

For both incoming status and control packets, byte 2 is the source address.
The bus selects `0x4B` for source `0x50` and `0x62` for other ordinary sources,
including `0x51` and controller `0x0F`. Outgoing controller commands use `0x62`.

In the captured 240A2 cascade frame `F7 02 50 51 10 03 40 00 03 8F`, the
master (`50`) sends a control packet (`10`) to unit `51`. The three payload
bytes are `40 00 03`. Seed `0x4B` produces the recorded checksum `8F`.
Seed `0x62` produces `FB`, which the receiver must reject.

## Algorithm

```
byte likely_crc_calc(const byte * buffer,uint len,ushort seed){
  ushort result;

  if (len < 2) {
    result = 0x00;
  }
  else {
    result = 0xff;

    for (uint i = 0; i < len; i++){
      result = result << 1;

      if (result > 0xff){
        result = (result & 0xff) ^ seed;
      }

      // this is important!!
      // the checksum is calculated
      // based on the lower byte, i.e.
      // only the lower byte is XOR-ed
      result = ((byte)result) ^ (ushort)buffer[i];
    }

  }

  return result;
}
```

### Working Code
There is a [working C/C++ code](/src/checksum.cpp) with test vectors derived from line captures. It can be compiled with GCC as follows:

```
gcc -g crc.cpp
```

It will produce the default a.out file in the current working directory that will run the tests if executed.

[Link to the working code with test cases](/src/checksum.cpp)


