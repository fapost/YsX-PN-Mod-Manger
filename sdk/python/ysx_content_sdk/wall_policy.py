"""Read-only mirror of world_core's systems.ini checks for wall movement."""
import math
import re
import struct


def validate(mod_id, path, maps, declarations):
    if not path.exists():
        return 0
    raw = path.read_bytes()

    def check(ok, message):
        if not ok:
            raise ValueError(f'{path}: {message}')

    check(len(raw) <= 65536 and b'\0' not in raw, 'invalid systems.ini')
    sections = {}
    current = None
    for line in raw.decode('utf-8-sig').lower().splitlines():
        line = line.strip()
        if not line or line.startswith(('#', ';')):
            continue
        if line.startswith('[') and line.endswith(']'):
            name = line[1:-1]
            check(name.startswith(('map.', 'zone.')) and name not in sections, line)
            current = sections[name] = {}
        else:
            key, sep, value = line.partition('=')
            check(current is not None and sep and key.strip() not in current, line)
            current[key.strip()] = value.strip()
    if not sections:
        return 0
    providers = [k for k in declarations if k.endswith('/system.wall_run')]
    check(len(providers) == 1, 'need one wall_run provider')
    wall = providers[0]
    category = declarations[wall].split('|', 1)[1].lower()
    rules = {}
    for section in sorted(sections):
        fields = sections[section]
        zone = section.startswith('zone.')
        allowed = {'policy', 'allow', 'deny', 'deny_category', 'temporary_grant', 'require'}
        if zone:
            allowed.update(('map', 'bounds'))
        check(fields.keys() <= allowed, 'unknown field in ' + section)
        parent_ok, parent_grant = True, False
        if zone:
            parent = 'map.' + fields.get('map', '')
            check(len(section) > 5 and parent in rules, 'invalid zone ' + section)
            parent_ok, parent_grant = rules[parent]
            coords = []
            for val in fields.get('bounds', '').split(','):
                x = float(val)
                check(math.isfinite(x) and abs(x) <= 100000 and '_' not in val, 'bad coordinate')
                bits, = struct.unpack('<I', struct.pack('<f', x))
                coords.append(struct.unpack('<f', struct.pack('<I', bits & ~3))[0])
            check(len(coords) == 6 and all(coords[i] < coords[i+3] for i in range(3)), 'invalid bounds')
        else:
            check(re.fullmatch('mp_mod_[a-z0-9_-]{0,56}', maps.get(section, '')), 'unknown scene ' + section)
        for key in ('allow', 'deny', 'temporary_grant', 'require', 'deny_category'):
            value = fields.get(key, '').removesuffix(',').strip()
            check(value in ('', category if key == 'deny_category' else wall) and
                  (value or not fields.get(key)), 'invalid ' + key)
        policy = fields.get('policy') or ('inherit' if zone else '')
        check(policy in ('allow_list', 'inherit', 'deny_external'), 'invalid policy')
        check(policy == 'allow_list' or not fields.get('allow'), 'allow requires allow_list')
        permit = parent_ok and not (fields.get('deny') or fields.get('deny_category'))
        if policy == 'allow_list':
            permit = permit and bool(fields.get('allow'))
        if policy == 'deny_external':
            permit = permit and wall.startswith(mod_id + '/')
        grant = parent_grant or bool(fields.get('temporary_grant'))
        check(permit or not fields.get('temporary_grant'), 'grant denied')
        check(not fields.get('require') or (permit and grant), 'unsatisfied requirement')
        rules[section] = permit, grant
    return len(rules)
