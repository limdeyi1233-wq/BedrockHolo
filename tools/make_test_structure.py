"""Writes tests/data/test_house.mcstructure: a 7x5x7 house (stone floor, oak plank walls, glass windows, a door gap, stairs roof edge)."""
import struct, sys

def tag(t, name, payload): return bytes([t]) + struct.pack('<H', len(name)) + name.encode() + payload
def s(v): return struct.pack('<H', len(v.encode())) + v.encode()
def i32(v): return struct.pack('<i', v)
def compound(items): return b''.join(items) + b'\0'
def lst(t, items): return bytes([t]) + i32(len(items)) + b''.join(items)

SX, SY, SZ = 7, 5, 7
palette = [('minecraft:air', {}), ('minecraft:stone', {}), ('minecraft:oak_planks', {}),
           ('minecraft:glass', {}), ('minecraft:oak_log', {'pillar_axis': 'y'}),
           ('minecraft:oak_stairs', {'weirdo_direction': 3, 'upside_down_bit': 0})]
def block(x, y, z):
    edge_x, edge_z = x in (0, SX - 1), z in (0, SZ - 1)
    if y == 0: return 1
    if y == SY - 1: return 2
    if edge_x and edge_z: return 4
    if edge_x or edge_z:
        if z == 0 and x == 3 and y in (1, 2): return 0          # door
        if y == 2 and (x == 3 or z == 3): return 3              # windows
        return 2
    return 0
idx = [block(x, y, z) for x in range(SX) for y in range(SY) for z in range(SZ)]
idx[(3 * SY + 1) * SZ + 0]  # door cell stays air
def state(k, v): return tag(8, k, s(v)) if isinstance(v, str) else tag(3, k, i32(v)) if k != 'upside_down_bit' else tag(1, k, bytes([v]))
pal = [compound([tag(8, 'name', s(n)), tag(10, 'states', compound([state(k, v) for k, v in st.items()])), tag(3, 'version', i32(18168865))]) for n, st in palette]
root = tag(10, '', compound([
    tag(3, 'format_version', i32(1)),
    tag(9, 'size', lst(3, [i32(SX), i32(SY), i32(SZ)])),
    tag(10, 'structure', compound([
        tag(9, 'block_indices', lst(9, [lst(3, [i32(v) for v in idx]), lst(3, [i32(-1)] * len(idx))])),
        tag(9, 'entities', lst(10, [])),
        tag(10, 'palette', compound([tag(10, 'default', compound([
            tag(9, 'block_palette', lst(10, pal)),
            tag(10, 'block_position_data', compound([]))]))]))])),
    tag(9, 'structure_world_origin', lst(3, [i32(0), i32(0), i32(0)]))]))
open(sys.argv[1], 'wb').write(root)
