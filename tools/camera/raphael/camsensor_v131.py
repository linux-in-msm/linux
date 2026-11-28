#!/usr/bin/env python3
"""Make the register tables of a camera sensor, as a kernel camera driver reads them, out of
Android 10 / QTI camera sensor module files ("QTI Chromatix Header", "Parameter Parser
V1.3.1 (1807311300)"): /vendor/lib64/camera/com.qti.sensormodule.<vendor>_<chip>.bin

usage: camsensor_v131.py MODULE.bin OUT.tab
       camsensor_v131.py MODULE.bin -                  (lists what it found, writes nothing)
       camsensor_v131.py --text MODULE.bin OUT.txt     (the readable dump; OUT.tab is not written)

File layout (all little endian), verified on the eight raphael module files:

  0x00  "QTI Chromatix Header"
  0x1c  file size
  0x28  "Parameter Parser V1.3.1 (1807311300)"
  0x98  u32 offset of the section table, u32 number of sections
  section table, 24-byte { u64 kind, u64 offset, u64 size }:
        kind 0 -- the property stream, kind 1 -- the data pool,
        kind 2 -- 24 zero bytes (the last section, at the end of the file)

  property stream: size / 72 entries of 72 bytes, the first at the section's offset:
        +0x00 u64 id (1, 2, 3, ... in the XML's order, unique)
        +0x08 char name[24], NUL padded
        +0x20 u64, +0x28 u64 (0 or 1: whether the entry has children / a value)
        +0x30 u64 0xffffffff for a leaf, 0 for the containers
        +0x38 u64 offset of the value in the data pool
        +0x40 u64 size of the value in the data pool

  The values sit in the data pool in entry order, so the entries' (offset, size) pairs tile
  the pool. A value is one of:
    - a string (NUL terminated);
    - a string reference: { u64 length, u64 entry id }, the characters being the value of
      the entry with that id (moduleName is "ofilm" for the ofilm modules, and the entry id
      it names holds it; the same shape is used for every *Name property);
    - a scalar: one u64 (sensorSlaveAddress, laneAssign, ...);
    - an array: "regSetting" is an array of 80-byte elements
        { u64 slave present, u64 slave entry id, u64 address, u64 data count,
          u64 data entry id, u64 address bytes, u64 data bytes, u64 operation (0 write),
          u64 delay present, u64 delay entry id }
      whose data entry holds `data count` u64 values (16-bit registers are written a byte at
      a time, so a 16-bit write is two elements) and whose delay entry holds the delay in
      microseconds; "resolutionData" is an array of 272-byte elements; "streamConfiguration"
      is 64 bytes; "powerSetting" is an array of 3-u64 { kind, value, delay in ms };
    - a struct: "sensorDriverData" (808 bytes for the imx586) begins with the sensor
      driver's numbers, at these offsets in that value: slave address 0x28, address bytes
      0x30, data bytes 0x38, id register 0x40, id 0x48, id mask 0x50, power up {count
      0x60, powerSetting entry id 0x68}, power down {count 0x70, entry id 0x78}, then the
      addresses of the gain and integration time registers.

  A "resolutionData" element, 34 u64 (272 bytes): colour filter arrangement in CamX's order
  (0 BGGR, 1 GBRG, 2 GRBG, 3 RGGB, 4 mono), ?, "streamConfiguration" entry id, line length,
  frame length, ?, ?, output pixel clock, downscale factor, downscale factor, double frames
  a second, data type, 0, "downScaleFactor" entry id, 14, 0, 0, "integrationInfo" entry id,
  number of writes, "regSetting" entry id, 0 x 5, then the entry ids of this mode's
  ZZHDRInfo, RemosaicTypeInfo, capability, IHDRSeamlessInfo and next streamConfiguration.

  A "streamConfiguration" value, 8 u64 (64 bytes): 0, data type, x, y, width, height, bits
  a pixel, 1.  (The second mode's is 128 bytes: it carries the four numbers of a second
  stream after the first.)

OUT.tab: "RWCTAB02", then { slave (8-bit address), address bytes and data bytes of the id
read, id address, id, id mask, lane assignment, number of modes } as 32-bit words; per mode
{ width, height, x, y, lanes (trios with C-PHY), C-PHY, settle, output pixel clock, line
length, frame length, frames a second x 1000, data type }; the power sequences "pwrup" and
"pwrdn" as name[8], count and count x { kind u16 (0 MCLK, 1 VANA, 2 VDIG, 3 VIO, 8 RESET;
6 and 7 are the vendor's own rails, see the dump), value u16 (MCLK in kHz), 0 u32, delay in
us u32 }; the number of tables, and each table: name[8], count, then count x { address u16,
data u16, address bytes u8, data bytes u8, operation u8, 0 u8, delay in us u32 }. The
modes' own tables are res0, res1, ...; then on, off, holdon, holdoff, init, tpgoff, tpgon,
deinit.
"""
import struct
import sys

TYPES = {0: 'MCLK', 1: 'VANA', 2: 'VDIG', 3: 'VIO', 4: 'VAF', 5: 'FLASH', 6: 'V6', 7: 'V7',
         8: 'RESET', 9: 'STANDBY'}
CFA = {0: 'BGGR', 1: 'GBRG', 2: 'GRBG', 3: 'RGGB', 4: 'mono'}
RES_ELEM = 272
LEAF = {'slaveAddr', 'registerData', 'delayUs'}
ROLES = {'regToRealGain': ['on', 'off', 'holdon', 'holdoff'],
         'slaveSettings': ['slaveon', 'slaveoff'],
         'initSettings': ['init'],
         'testPatternData': ['tpgoff', 'tpgon'],
         'deInitSettings': ['deinit']}


class Module:
    def __init__(self, path):
        self.data = d = open(path, 'rb').read()
        self.path = path
        if not d.startswith(b'QTI Chromatix Header') or b'Parameter Parser V1.3.1' not in d[:0x60]:
            raise SystemExit('%s: not a module file of the kind known here' % path)
        dir_off, nsect = struct.unpack_from('<II', d, 0x98)
        self.sections = [struct.unpack_from('<3Q', d, dir_off + 24 * i) for i in range(nsect)]
        if len(self.sections) < 2 or self.sections[0][0] != 0 or self.sections[1][0] != 1:
            raise SystemExit('%s: unexpected section table' % path)
        stream_off, stream_size = self.sections[0][1], self.sections[0][2]
        self.pool_off, self.pool_size = self.sections[1][1], self.sections[1][2]
        if stream_size % 72:
            raise SystemExit('%s: the property stream is not a whole number of entries' % path)
        self.recs = []
        for i in range(stream_size // 72):
            off = stream_off + 72 * i
            sid = struct.unpack_from('<Q', d, off)[0]
            name = d[off + 8:off + 0x20].split(b'\0')[0].decode('latin1')
            a, b, c = struct.unpack_from('<3Q', d, off + 0x30)
            self.recs.append({'off': off, 'a': a, 'b': b, 'c': c, 'id': sid, 'name': name})
        self.by_id = {r['id']: k for k, r in enumerate(self.recs)}

    def value(self, k):
        if k is None or k >= len(self.recs):
            return b''
        b, c = self.recs[k]['b'], self.recs[k]['c']
        if b > self.pool_size or c > self.pool_size:
            return b''
        return self.data[self.pool_off + b:self.pool_off + min(b + c, self.pool_size)]

    def u64s(self, k):
        v = self.value(k)
        return struct.unpack('<%dQ' % (len(v) // 8), v[:len(v) // 8 * 8])

    def find(self, name):
        for k, r in enumerate(self.recs):
            if r['name'] == name:
                return k
        return None

    def string(self, k, depth=0):
        """A string value, following a {length, entry id} reference."""
        v = self.value(k)
        if len(v) == 16 and depth < 4:
            length, sid = struct.unpack('<2Q', v)
            j = self.by_id.get(sid)
            if j is not None and 0 < length <= 512:
                s = self.value(j)[:length].split(b'\0')[0]
                if all(32 <= ch < 127 or ch == 0 for ch in s):
                    return s.decode('latin1')
        return v.split(b'\0')[0].decode('latin1')

    def scalar(self, k):
        u = self.u64s(k)
        return u[0] if u else 0

    def regsetting(self, k):
        v = self.value(k)
        writes = []
        for i in range(len(v) // 80):
            (has_slave, slave_id, address, count, data_id, address_bytes, data_bytes, operation,
             has_delay, delay_id) = struct.unpack_from('<10Q', v, 80 * i)
            j = self.by_id.get(data_id)
            values = self.u64s(j) if j is not None else ()
            delay = 0
            if has_delay:
                j = self.by_id.get(delay_id)
                if j is not None:
                    dv = self.u64s(j)
                    delay = dv[0] if dv else 0
            for n in range(max(count, 1)):
                value = values[n] if n < len(values) else (values[0] if values else None)
                if value is None:
                    raise SystemExit('%s: register value %#x of %#x not resolvable'
                                     % (self.path, data_id, address))
                writes.append((address, value, address_bytes, data_bytes, operation, delay))
        return writes

    def driver(self):
        k = self.find('sensorDriverData')
        v = self.value(k)
        if len(v) < 0x80:
            raise SystemExit('%s: the sensor driver structure is missing' % self.path)

        def g(o):
            return struct.unpack_from('<Q', v, o)[0]
        return {'slave': g(0x28), 'address_bytes': g(0x30), 'data_bytes': g(0x38),
                'id_address': g(0x40), 'chip_id': g(0x48), 'id_mask': g(0x50),
                'pwrup_count': g(0x60), 'pwrup_id': g(0x68),
                'pwrdn_count': g(0x70), 'pwrdn_id': g(0x78),
                'regs': [g(0x80), g(0x88), g(0x90), g(0x98)]}

    def power(self, sid, count):
        k = self.by_id.get(sid)
        if k is None:
            return []
        u = self.u64s(k)
        return [list(u[i:i + 3]) for i in range(0, min(len(u), 3 * count), 3)]

    def modes(self):
        k = self.find('resolutionData')
        v = self.value(k)
        if not v or len(v) % RES_ELEM:
            raise SystemExit('%s: the resolution data is not %d-byte elements' % (self.path, RES_ELEM))
        out = []
        for i in range(len(v) // RES_ELEM):
            e = v[RES_ELEM * i:RES_ELEM * (i + 1)]
            u = struct.unpack_from('<34Q', e, 0)
            stream = self.u64s(self.by_id.get(u[2]))
            out.append({'cfa': u[0], 'stream_id': u[2], 'line_length': u[3], 'frame_length': u[4],
                        'pixel_clock': u[7], 'downscale': u[8], 'fps': struct.unpack_from('<d', e, 80)[0],
                        'integration_id': u[17], 'nwrites': u[18], 'regset_id': u[19],
                        'stream': {'data_type': stream[1], 'x': stream[2], 'y': stream[3],
                                   'width': stream[4], 'height': stream[5], 'bits': stream[6]}
                        if len(stream) >= 7 else {}})
        return out


def tables_of(m, modes):
    """(name, writes) in the order the XML has them: the modes', then the stream, hold, slave,
    init and test pattern ones."""
    out, mode_ids = [], {mode['regset_id'] for mode in modes}
    for i, mode in enumerate(modes):
        out.append(('res%d' % i, m.regsetting(m.by_id.get(mode['regset_id']))))
    used = {}
    for k, r in enumerate(m.recs):
        if r['name'] != 'regSetting' or r['id'] in mode_ids:
            continue
        j, owner = k - 1, None
        while j >= 0:
            if m.recs[j]['name'] not in LEAF and m.recs[j]['name'] != 'regSetting':
                owner = m.recs[j]['name']
                break
            j -= 1
        names = ROLES.get(owner)
        if not names:
            continue
        n = used.get(owner, 0)
        used[owner] = n + 1
        if n < len(names):
            out.append((names[n], m.regsetting(k)))
    return out


def main():
    args = sys.argv[1:]
    as_text = False
    if args and args[0] == '--text':
        as_text = True
        args = args[1:]
    if len(args) < 2:
        sys.exit(__doc__)
    m = Module(args[0])
    drv = m.driver()
    lane = m.scalar(m.find('laneAssign'))
    slave = drv['slave']
    k = m.find('sensorSlaveAddress')
    if k is not None and m.value(k):
        v = m.scalar(k)
        if v:
            slave = v
    sensor = m.string(m.find('sensorName')) or m.string(m.find('moduleName'))
    module = m.string(m.find('moduleName'))
    up = m.power(drv['pwrup_id'], drv['pwrup_count'])
    dn = m.power(drv['pwrdn_id'], drv['pwrdn_count'])
    modes = m.modes()
    tables = tables_of(m, modes)
    lanes = bin(lane).count('1')

    if as_text:
        out = []
        w = out.append
        w('module file: %s' % args[0])
        w('sensor: %s     module: %s' % (sensor, module))
        w('I2C slave address (8-bit write): %#04x' % slave)
        w('chip id: register %#06x = %#06x, mask %#08x (%d address bytes, %d data bytes)'
          % (drv['id_address'], drv['chip_id'], drv['id_mask'], drv['address_bytes'], drv['data_bytes']))
        w('lane assignment: %#06x (%d lanes), combo mode %d'
          % (lane, lanes, m.scalar(m.find('isComboMode'))))
        w('register addresses: x/y output size %#x/%#x, frame/line length %#x/%#x'
          % tuple(drv['regs']))
        w('')
        w('power up:')
        for t, v, dly in up:
            w('  %-6s value %-10d delay %d ms' % (TYPES.get(t, 'kind%d' % t), v, dly))
        w('power down:')
        for t, v, dly in dn:
            w('  %-6s value %-10d delay %d ms' % (TYPES.get(t, 'kind%d' % t), v, dly))
        w('')
        for i, mode in enumerate(modes):
            s = mode['stream']
            w('mode %d: %dx%d at %d,%d, %s, %d bits a pixel, data type %#x'
              % (i, s.get('width', 0), s.get('height', 0), s.get('x', 0), s.get('y', 0),
                 CFA.get(mode['cfa'], str(mode['cfa'])), s.get('bits', 0), s.get('data_type', 0)))
            w('    line length %d, frame length %d, %.2f fps, downscale %d, output pixel clock %d, %d writes'
              % (mode['line_length'], mode['frame_length'], mode['fps'], mode['downscale'],
                 mode['pixel_clock'], len(dict(tables)['res%d' % i])))
        w('')
        for name, writes in tables:
            w('%s: %d writes' % (name, len(writes)))
            for a, v, ab, db, op, dly in writes:
                w('  %#06x = %#04x%s' % (a, v, ' delay %d us' % dly if dly else ''))
            w('')
        open(args[1], 'w').write('\n'.join(out) + '\n')
        print('camsensor_v131.py: %s: %d lines, %s: %s, slave %#x, lane %#x, %d modes'
              % (args[1], len(out), sensor, module, slave, lane, len(modes)))
        return

    print('camsensor_v131.py: %s: %s, module %s' % (args[0].split('/')[-1], sensor, module))
    print('  slave %#04x, id %#06x at %#06x (%d/%d bytes, mask %#x), lane assignment %#04x (%d lanes)'
          % (slave, drv['chip_id'], drv['id_address'], drv['address_bytes'], drv['data_bytes'],
             drv['id_mask'], lane, lanes))
    for nm, seq in (('pwrup', up), ('pwrdn', dn)):
        print('  %s: ' % nm + ' '.join('%s=%d+%dms' % (TYPES.get(t, 'kind%d' % t), v, d) for t, v, d in seq))
    for i, mode in enumerate(modes):
        s = mode['stream']
        print('  mode %d: %sx%s at %s,%s dt %#x %d bits, %s, line %d, frame %d, %.2f fps, pclk %d'
              % (i, s.get('width'), s.get('height'), s.get('x'), s.get('y'), s.get('data_type', 0),
                 s.get('bits', 0), CFA.get(mode['cfa'], mode['cfa']), mode['line_length'],
                 mode['frame_length'], mode['fps'], mode['pixel_clock']))
    for name, writes in tables:
        first = ' '.join('%x=%x' % (a, v) for a, v, _, _, _, _ in writes[:8])
        print('  %-8s %3d writes: %s%s' % (name, len(writes), first, ' ...' if len(writes) > 8 else ''))
    if args[1] == '-':
        return

    out = bytearray(b'RWCTAB02')
    out += struct.pack('<8I', slave, drv['address_bytes'], drv['data_bytes'], drv['id_address'],
                       drv['chip_id'], drv['id_mask'], lane, len(modes))
    for mode in modes:
        s = mode['stream']
        out += struct.pack('<12I', s.get('width', 0), s.get('height', 0), s.get('x', 0), s.get('y', 0),
                           lanes, 0, 0, mode['pixel_clock'], mode['line_length'],
                           mode['frame_length'], int(round(mode['fps'] * 1000)), s.get('data_type', 0))
    for nm, seq in (('pwrup', up), ('pwrdn', dn)):
        out += nm.encode().ljust(8, b'\0') + struct.pack('<I', len(seq))
        for t, v, dly in seq:
            out += struct.pack('<HHBBBBI', t & 0xffff, (v // 1000 if t == 0 else v) & 0xffff,
                               0, 0, 0, 0, dly * 1000)
    out += struct.pack('<I', len(tables))
    for name, writes in tables:
        out += name.encode().ljust(8, b'\0') + struct.pack('<I', len(writes))
        for a, v, ab, db, op, dly in writes:
            out += struct.pack('<HHBBBBI', a & 0xffff, v & 0xffff, ab & 0xff, db & 0xff, op & 0xff, 0, dly)
    open(args[1], 'wb').write(out)
    print('camsensor_v131.py: %s: %d bytes' % (args[1], len(out)))


main()
