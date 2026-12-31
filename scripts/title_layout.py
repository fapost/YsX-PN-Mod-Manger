"""Compose the S1 title & camp MOD pages using the local game's native settings widgets."""
import json
import sys
from copy import deepcopy
from pathlib import Path

CAMP_MOD_ICON_NO = 39990  # Custom prompt ID resolved in ui_core to Mouse::Middle / Gamepad::L3


def _walk(n):
    yield n
    for c in n.get('children', []):
        yield from _walk(c)


def _add_mods_panel(root, items, opt, tabs, wood, title, cursor, uid_box, layer, px, py):
    def part(group, base, name, x, y, **props):
        uid_box[0] += 1
        n = {k: deepcopy(v) for k, v in base.items() if k != 'children'}
        n.update(name=name, id=uid_box[0], pos=dict(x=x, y=y, z=0), children=[], flag=670, render_layer=layer)
        n.update(props)
        group['children'].append(n)
        return n

    def text(group, name, x, y, width, size, dark=False):
        n = part(group, opt[40] if dark else opt[48], name, x, y, width=width, height=74, font_size=size,
                 alpha=1, str_key='', str_key_hash=0, min_line_scale=0.5)
        if not dark:
            n.update(color=dict(r=1, g=1, b=1), outline_thickness=1, align=1)
        return n

    panel = part(root, items, 'mods_panel', px, py, flag=671)
    part(panel, wood[6], 'wood_top', 0, 0, pivot=0)
    part(panel, wood[9], 'wood_bottom', 0, 524, pivot=0)
    part(panel, title[2], 'plaque', -114, 80)
    part(panel, title[4], 'emblem', 152, 80)
    text(panel, 'heading', 346, 80, 280, 55)
    part(panel, opt[32], 'frame', 190, 132, width=1630, height=860)
    # Overlap the slanted ends and draw the selected card above its neighbours.
    for selected in (False, True):
        for i in range(5):
            card = part(panel, tabs[2], ('active' if selected else 'tab') + str(i),
                        690 + i * 168, 180, pivot=7, sprite_flag=0,
                        width=218 if selected else 194, height=76 if selected else 57,
                        alpha=0.93 if selected else 0.66)
            card.pop('mouse_action', None)
    for i in range(5):
        x = 706 + i * 168
        text(panel, 'tabname' + str(i), x, 151, 135, 32)
        text(panel, 'selected' + str(i), x, 142, 151, 38)

    def prompt(name, x, action, y=1027, size=46):
        icon = part(panel, tabs[7], name, x, y, icon_no=action, width=size, height=size)
        icon.pop('mouse_action', None)  # Panel click handling also works with the menu script paused.

    prev, nxt = tabs[7]['icon_no'], tabs[9]['icon_no']
    assert (prev, nxt) == (30005, 30006) and tabs[7]['is_button_prompt']
    prompt('left', 550, prev, 145, 64)
    prompt('right', 1500, nxt, 145, 64)
    prompt('prev_key', 360, prev)
    prompt('next_key', 418, nxt)
    prompt('up_key', 800, 30001)
    prompt('down_key', 858, 30002)
    prompt('toggle_key', 1210, 4097)
    prompt('back_key', 1650, 4098)
    part(panel, opt[36], 'section', 248, 184, width=370)
    text(panel, 'category', 433, 208, 335, 35)
    for i in range(8):
        y = 281 + i * 79
        r = part(panel, items, 'row' + str(i), 0, y)
        part(r, opt[39], 'background', 250, -34, width=1490, height=68)
        part(r, cursor, 'pointer', 212, 0, pivot=8, width=115, height=77)
        text(r, 'name', 282, 0, 929, 39, True)
        text(r, 'detail', 282, 0, 1400, 32, True)
        part(r, opt[46], 'track', 1280, -28, width=400)
        part(r, opt[47], 'off', 1280, -28, width=200)
        part(r, opt[47], 'on', 1480, -28, width=200)
        text(r, 'offlabel', 1380, 0, 180, 36)
        text(r, 'onlabel', 1580, 0, 180, 36)
    text(panel, 'info', 270, 903, 1440, 34, True)
    text(panel, 'help', 547, 1027, 190, 34)
    text(panel, 'select', 962, 1027, 140, 34)
    text(panel, 'toggle', 1330, 1027, 174, 34)
    text(panel, 'back', 1750, 1027, 140, 36)
    return panel


def _make_clip(name, root_id, panel_id, opening):
    a0, a1 = (0, 1) if opening else (1, 0)
    x0, x1 = (120, 0) if opening else (0, 120)
    return dict(
        name=name, start_time=0, end_time=0.2, flag=0, node_closed=True,
        Curves=[
            dict(item=root_id, target=4, Curve=dict(
                name='alpha', target='', attr=12, pre=0, post=0,
                Keys=[
                    dict(time=0, interp=5, in_x=0, in_y=0, out_x=0, out_y=0, value=[a0]),
                    dict(time=0.2, interp=0, in_x=0, in_y=0, out_x=0, out_y=0, value=[a1]),
                ])),
            dict(item=panel_id, target=0, Curve=dict(
                name='position', target='', attr=14, pre=0, post=0,
                Keys=[
                    dict(time=0, interp=5, in_x=0, in_y=0, out_x=0, out_y=0, value=[x0, 0, 0]),
                    dict(time=0.2, interp=0, in_x=0, in_y=0, out_x=0, out_y=0, value=[x1, 0, 0]),
                ])),
        ],
    )


def build(src, out, camp_out=None):
    def load(folder, name):
        return json.loads((src / folder / (name + '.lay')).read_text('utf-8-sig'))

    def nodes(name):
        return list(_walk(load('ui_eng', name)['Layout']['Root']))

    opt = nodes('menu_option')
    tabs = nodes('menu_part_text_tab')
    wood = nodes('menu_part_background')
    title = nodes('menu_part_title')
    assert [opt[i]['name'] for i in (32, 39, 46, 47)] == ['SettingWindow','Background','SelectBackground','SelectSlider']
    cursor = next(x for x in opt if x['name'] == 'SettingCursor')
    out.mkdir(parents=True, exist_ok=True)
    if camp_out is None:
        camp_out = out.parent / 'camp'
    camp_out.mkdir(parents=True, exist_ok=True)

    for folder in ('ui', 'ui_eng', 'ui_fre', 'ui_ger', 'ui_spa'):
        # 1. Title screen layout (title_menu_list.lay)
        doc = load(folder, 'title_menu_list')
        root = doc['Layout']['Root']
        _, items, template = root['children']
        uid_box = [max(n['id'] for n in _walk(root))]

        def tpart(group, base, name, x, y, **props):
            uid_box[0] += 1
            n = {k: deepcopy(v) for k, v in base.items() if k != 'children'}
            n.update(name=name, id=uid_box[0], pos=dict(x=x, y=y, z=0), children=[], flag=670, render_layer=4)
            n.update(props)
            group['children'].append(n)
            return n

        # Japanese UI capitals are angular. Keep the same UI face as a live-text fallback.
        head = tpart(template, opt[48], 'mods_heading', 0, -5, width=464, height=74,
                     font_size=64 if folder == 'ui' else 70, alpha=1, str_key='', str_key_hash=0,
                     min_line_scale=0.5, color=dict(r=1, g=1, b=1), align=1, flag=671,
                     font_type=0 if folder == 'ui' else 2, outline_thickness=0,
                     shadow_color=dict(r=0, g=0, b=0), shadow_offset=dict(r=2, g=2, b=1))
        assert head['name'] == 'mods_heading'
        # Place baked Mods caption at (1856, 1420), well outside column 1 (464..928)
        # which TitleMenuItem::OnFocus uses as the blank focused-state UV of row 0..7 buttons
        # (including row 3 Time Attack at y=1408..1504).
        tpart(template, template['children'][0], 'mods_caption', 0, -6, flag=671,
              width=128, height=72, uv=dict(x=1856, y=1420, z=128, w=72))
        tpart(template, template['children'][0], 'mods_logo', 0, -5, flag=671,
              tex='ui_mod_label', tex_w=576, tex_h=256, width=144, height=64,
              sprite_flag=0, uv=dict(x=0, y=0, z=576, w=256))
        # S1 auto-size uses the UV extent even for mouse bounds. Keep the native
        # button geometry with a transparent region of the same title atlas.
        btn = template['children'][0]
        assert (btn['uv']['z'], btn['uv']['w'], btn['pivot']) == (464, 96, 8)
        tpart(template, btn, 'mods_hit', 0, 0, flag=btn['flag'] | 1, uv=dict(btn['uv'], x=480, y=1296))
        _add_mods_panel(root, items, opt, tabs, wood, title, cursor, uid_box, 4,
                        -root['pos']['x'], -root['pos']['y'])
        assert len({n['id'] for n in _walk(root)}) == len(list(_walk(root)))
        (out / (folder + '.lay')).write_text(json.dumps(doc, ensure_ascii=False), 'utf8')

        # 2. In-game Camp Menu layout (menu_camp_root.lay)
        camp_src = src / folder / 'menu_camp_root.lay'
        if not camp_src.is_file():
            continue
        cdoc = load(folder, 'menu_camp_root')
        croot = cdoc['Layout']['Root']
        # Camp node IDs are negative (-268435456..); start new IDs safely above max (at least 10000).
        cuid_box = [max(10000, max(n['id'] for n in _walk(croot)))]
        # Reuse clean camp nodes for container & native ui_camp text-sprite templates.
        group_tpl = next(c for c in croot['children'] if c.get('name') == 'TopRight')
        camp_txt_tpl = next(n for n in _walk(croot) if n.get('name') == 'Text' and n.get('tex') == 'ui_camp')

        def cpart(group, base, name, x, y, **props):
            cuid_box[0] += 1
            n = {k: deepcopy(v) for k, v in base.items() if k != 'children'}
            n.update(name=name, id=cuid_box[0], pos=dict(x=x, y=y, z=0), children=[], flag=670, render_layer=0)
            n.pop('mouse_action', None)
            n.update(props)
            group['children'].append(n)
            return n

        # Hardware-dynamic prompt right below the top-left Main Menu title banner,
        # matching vanilla Camp Menu 64x64 KeyIcon_* and 192x96 ui_camp label sizing.
        prompt_grp = cpart(croot, group_tpl, 'mods_camp_prompt', 0, 0, alpha=1)
        cpart(prompt_grp, tabs[7], 'mods_camp_icon', 250, 178,
              icon_no=CAMP_MOD_ICON_NO, is_button_prompt=True, tex='ui_key',
              pivot=8, width=64, height=64, flag=4766, alpha=1)
        cpart(prompt_grp, camp_txt_tpl, 'mods_camp_caption', 352, 174,
              pivot=8, width=192, height=96, flag=671, alpha=1,
              uv=dict(x=1824, y=1248, z=192, w=96))
        cpart(prompt_grp, camp_txt_tpl, 'mods_camp_logo', 366, 178,
              pivot=8, tex='ui_mod_label', tex_w=576, tex_h=256,
              width=186, height=83, sprite_flag=0, flag=671, alpha=1,
              uv=dict(x=0, y=0, z=576, w=256))
        cpart(prompt_grp, opt[48], 'mods_camp_label', 294, 178,
              width=220, height=64, pivot=4, align=0, font_size=50, flag=671, alpha=1,
              str_key='', str_key_hash=0, min_line_scale=0.5,
              font_type=0 if folder == 'ui' else 2,
              color=dict(r=0.96, g=0.99, b=1.0), outline_thickness=3,
              shadow_color=dict(r=0, g=0, b=0), shadow_offset=dict(r=2, g=2, b=1))

        # Native 5-tab MOD panel + smooth fade/slide transition clips.
        cpanel = _add_mods_panel(croot, group_tpl, opt, tabs, wood, title, cursor, cuid_box, 0, 0, 0)
        clips = cdoc.setdefault('AnimationClips', [])
        clips = [c for c in clips if c.get('name') not in ('mods_in', 'mods_out')]
        clips.append(_make_clip('mods_in', croot['id'], cpanel['id'], True))
        clips.append(_make_clip('mods_out', croot['id'], cpanel['id'], False))
        cdoc['AnimationClips'] = clips
        assert len({n['id'] for n in _walk(croot)}) == len(list(_walk(croot)))
        (camp_out / (folder + '.lay')).write_text(json.dumps(cdoc, ensure_ascii=False), 'utf8')


if __name__ == '__main__':
    camp_dir = Path(sys.argv[3]) if len(sys.argv) > 3 else None
    build(Path(sys.argv[1]), Path(sys.argv[2]), camp_dir)
