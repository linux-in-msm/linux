# raphael camera sensor modules (Android 10 / "Parameter Parser V1.3.1")

Extracted from `fw-camera/camera/com.qti.sensormodule.*.bin` with `tools/camsensor_v131.py`.

## Format, as far as it is decoded

```
0x00 "QTI Chromatix Header", 0x1c u32 file size, 0x28 "Parameter Parser V1.3.1 (1807311300)"
0x98 u32 section-table offset, u32 number of sections
sections: 24-byte { u64 kind, u64 offset, u64 size }
          kind 0 = property stream, kind 1 = data pool, kind 2 = 24 zero bytes at the end
stream:   size/72 entries of 72 bytes: +0x00 u64 id, +0x08 char name[24],
          +0x30 u64 0xffffffff for a leaf, +0x38 u64 pool offset, +0x40 u64 pool size
pool:     the values, in entry order; a "{ u64 length, u64 entry id }" value is a string
          reference, a "regSetting" value is an array of 80-byte
          { slave present, slave id, address, data count, data id, address bytes,
            data bytes, operation, delay present, delay id }
          a "resolutionData" value is an array of 272-byte elements,
          a "streamConfiguration" value is 64 bytes, a "powerSetting" value is an array of
          { kind, value, delay in ms } triples, "sensorDriverData" is a struct of u64 whose
          slave address sits at +0x28, id register +0x40, id +0x48, mask +0x50
```
The script's docstring holds the full account. Every (offset, size) pair was checked to tile
the data pool exactly, and every register value was resolved through its entry id, so nothing
below is guessed: it is what the module files carry.

## The four chips

| | IMX586 | OV8856 | S5K3L6 | S5K3T2 |
|---|---|---|---|---|
| sensor name (tuning) | `imx586_raphael` | `ov8856_raphael` | `s5k3l6_raphael` | `s5k3t2_raphael` |
| modules | ofilm, luxvisions | ofilm, luxvisions | ofilm, luxvisions | sunny |
| I2C slave, 8-bit (7-bit) | 0x34 (0x1a) | 0x6c (0x36) | 0x20 (0x10) | 0xac (0x56) |
| chip id register | 0x0016 | 0x300b | 0x0000 | 0x0000 |
| chip id | 0x0586 | 0x885a | 0x30c6 | 0x3142 |
| id mask | 0xffffffff | 0xffffffff | 0xffffffff | 0xffffffff |
| address/data bytes | 2 / 2 | 2 / 2 | 2 / 2 | 2 / 2 |
| laneAssign | 0x3210 (4 lanes) | 0x3210 (4) | 0x3210 (4) | 0x3210 (4) |
| colour filter | RGGB | BGGR | GRBG | GRBG |
| data type | 0x2b (RAW10) | 0x2b | 0x2b | 0x2b |
| extra I2C slaves seen | 0xb0 (EEPROM) | 0xa0 (EEPROM) | 0xa2 (EEPROM) | 0xa8 (EEPROM) |

The slave address, the EEPROM address and the register write addresses all use the same
8-bit (write) addressing; the struct stores the id of `sensorName` next to the slave, which is
how the two were told apart.

## Modes (line/frame lengths are the sensor's own 0x0342/0x0340 values)

IMX586 -- 6 modes, 19.2 MHz MCLK:

| # | size | x,y | line | frame | fps | pixel clock (as stored) | writes |
|---|---|---|---|---|---|---|---|
| 0 | 8000x6000 | 0,0 | 15504 | 6060 | 15.69 | 839680000 | 92 |
| 1 | 4000x3000 | 0,0 | 8976 | 3064 | 30.01 | 459520000 | 92 |
| 2 | 4000x2250 | 0,375 | 8976 | 2324 | 30.00 | 174080000 | 92 |
| 3 | 4000x2250 | 0,375 | 8976 | 2324 | 60.01 | 696320000 | 96 |
| 4 | 1920x1080 | 40,210 | 5376 | 1142 | 120.09 | 290560000 | 92 |
| 5 | 1920x1080 | 0,0 | 5376 | 1338 | 240.23 | 733440000 | 92 |

OV8856 -- 2 modes: 3264x2448 @30.00 (line 1932, frame 2482, pclk 288000000), 3264x1836 @30.00
(same line/frame); 48 writes each.

S5K3L6 -- 3 modes: 4208x3120 @30.00 (line 4896, frame 3260), 4208x2352 @30.00 (same),
2104x1560 @60.00 (line 4896, frame 1632); pclk 480000000, 57 writes each.

S5K3T2 -- 2 modes: 5184x3880 @30.36 (line 5440, frame 4160), 2592x1940 @30.13 (line 10880,
frame 2064 -- the sensor counts the binned line in 2-pixel units); pclk 716800000 / 240000000,
62 writes each.

## Power sequences

Identical ordering on all four chips, only the extra rail differs (delays are the third field
of each triple, in ms):

```
power up:   kind7=1 +5ms, VANA=1, [kind6=1], VDIG=1, VIO=1, MCLK=19200000 (19.2 MHz) +10ms, RESET=1 +2ms
power down: RESET=0 +2ms, MCLK=0, VIO=0, VDIG=0, [kind6=0], VANA=0 +20ms, kind7=0
```
IMX586 is the only chip with both kind 7 and kind 6 (7 entries); OV8856/S5K3L6/S5K3T2 have 6
entries (kind 6 only, no kind 7). Kinds 0/1/2/3/8 are MCLK/VANA/VDIG/VIO/RESET; 6 and 7 are
the vendor's own rails and have no name in the file -- they are almost certainly the extra
2.8 V/1.8 V sensor rails that the board enables first and disables last, but the file does not
say which, so `RESET` (kind 8) and the numbered rails are reported as they are stored.

## Tables in the `.tab` files

`res0..resN` = the mode tables (what a driver writes after `init`), then `on`, `off`
(0x0100 = 1/0 for IMX586, OV8856; 0x0100 = 0x0100/0 for the Samsung parts),
`holdon`, `holdoff`, `init` (IMX586 103 writes, OV8856 190, S5K3L6 73, S5K3T2 281),
`tpgoff`, `tpgon`, `deinit`, `slaveon`/`slaveoff` where the XML has them.
`init` for the Samsung parts starts with the usual `0x0000 = 0x3142` / `0x0000 = 0x30c6`
id element and a 3 ms delay, i.e. those are in the file, not a parse artefact. The S5K3L6 and
S5K3T2 test pattern tables are a single `0x0000 = 0x0000` element (the vendor left them empty).

## Vendor cross-check (ofilm vs luxvisions)

All three pairs differ **only in the module name string** (`ofilm` vs `luxvisions`):
sensor name, slave address, chip id, mask, laneAssign, all six/three/two mode specs, power
sequences and every register table are byte-identical. (The tuned files agree as well: the
`com.qti.tuned.raphael_ofilm_ov8856.bin` and `..._luxvisions_ov8856.bin` are the same file by
md5, and so are the two S5K3L6 ones.) No inconsistency to report.

## Open points

* Kinds 6 and 7 of the power sequence have no name in the files (see above).
* Settle time and the C-PHY flag are not present in this format (V3.0.1 has them); the `.tab`
  writes 0 for both, so the driver must keep board defaults.
* The stored "output pixel clock" is not `line * frame * fps` (IMX586 mode 0: 839.68 MHz
  against 1.474 GHz); it is passed through unchanged and should be treated as a hint only.
* `sensorSlaveAddress` inside `moduleConfiguration` is empty in all eight files, so the slave
  address comes from the driver struct (the value the struct pairs with the `sensorName` entry
  id). The OV8856 (0x6c) and S5K3T2 (0xac) values are unusual 7-bit addresses (0x36 / 0x56) --
  worth checking against the schematic before trusting them in a DTS.

## Files

```
camsensor_v131.py                           the parser (RWCTAB02, same reader as camsensor.py)
imx586.txt ov8856.txt s5k3l6.txt s5k3t2.txt  the decoded module files, one per chip
imx586.tab ov8856.tab s5k3l6.tab s5k3t2.tab   the same data in the RWCTAB02 table format
```

The .txt dumps are the ofilm variants for the three dual sourced chips (the luxvisions dumps are
byte identical apart from the module name) and the sunny one for S5K3T2. The Android module
files themselves are not part of the tree; run

```
python3 camsensor_v131.py <com.qti.sensormodule.*.bin> <out.tab|->
```

on a copy pulled from the phone's /vendor/lib64/camera/ to regenerate them.
