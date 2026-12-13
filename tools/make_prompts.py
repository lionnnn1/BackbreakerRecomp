#!/usr/bin/env python3
"""Builds a button-prompt patch pack for Backbreaker: Vengeance.

The game reads update:\\PatchPackedOutputX360.pkh/.pkd (a title-update patch archive) on top of its
main archive. This script takes the original prompt images from the user's own game files, draws a
new set and writes a patch archive with only those images, for the game to mount as its title
update (title.update_root). The game files are never changed and no game art is stored here.

  make_prompts.py <set> <out_dir> [--game <game dir>] [--config <backbreaker.toml>]

Sets: xbox (modern Xbox look), playstation, switch, keyboard (from the hid.keybind_* settings in
the config file; the mouse is shown for the right stick when hid.mnk_mouse is on).
"""
import argparse
import io
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONT_BOLD = '/usr/share/fonts/TTF/DejaVuSans-Bold.ttf'
SS = 4  # supersampling factor for smooth edges

BUTTONS = 'media\\ui\\skins\\BBSkin\\Buttons\\'
CONTROLS = 'media\\ui\\Final_XUI\\Images\\GameControls\\'

# ---------------------------------------------------------------------------------------------
# Archive


def read_index(pkh_path):
    d = open(pkh_path, 'rb').read()
    count, _ = struct.unpack_from('<II', d, 0)
    o, ents = 8, {}
    while len(ents) < count and o + 4 <= len(d):
        ln, = struct.unpack_from('<I', d, o)
        o += 4
        name = d[o:o + ln].rstrip(b'\0').decode('latin1')
        o += ln
        off, size = struct.unpack_from('<II', d, o)
        o += 8
        ents[name] = (off, size)
    return ents


class Archive:
    def __init__(self, game_dir):
        base = os.path.join(game_dir, 'packedfilesx360', 'PackedOutputX360')
        self.index = read_index(base + '.pkh')
        self.pkd = open(base + '.pkd', 'rb')

    def read(self, name):
        off, size = self.index[name]
        self.pkd.seek(off)
        return self.pkd.read(size)

    def image(self, name):
        return Image.open(io.BytesIO(self.read(name))).convert('RGBA')


def write_pack(out_dir, files):
    """files: {archive name: bytes}. Writes PatchPackedOutputX360.pkh/.pkd (format of the original)."""
    os.makedirs(out_dir, exist_ok=True)
    names = sorted(files)
    name_bytes = sum(len(n.encode('latin1')) + 1 for n in names)
    index = bytearray(struct.pack('<II', len(names), name_bytes))
    with open(os.path.join(out_dir, 'PatchPackedOutputX360.pkd.tmp'), 'wb') as pkd:
        for n in names:
            data = files[n]
            off = pkd.tell()
            pkd.write(data)
            pkd.write(b'\0' * ((-pkd.tell()) % 0x800))
            raw = n.encode('latin1') + b'\0'
            index += struct.pack('<I', len(raw)) + raw + struct.pack('<II', off, len(data))
    with open(os.path.join(out_dir, 'PatchPackedOutputX360.pkh.tmp'), 'wb') as f:
        f.write(index)
    for ext in ('pkd', 'pkh'):
        os.replace(os.path.join(out_dir, f'PatchPackedOutputX360.{ext}.tmp'),
                   os.path.join(out_dir, f'PatchPackedOutputX360.{ext}'))


def tga_bytes(img):
    """32-bit RLE TGA, bottom-left origin: the variant the game's own images use."""
    buf = io.BytesIO()
    img.convert('RGBA').save(buf, format='TGA', compression='tga_rle', orientation=-1)
    return buf.getvalue()


# ---------------------------------------------------------------------------------------------
# Drawing helpers (everything is drawn SS times larger, then scaled down)


def font(px):
    return ImageFont.truetype(FONT_BOLD, max(4, int(px)))


def canvas(w, h):
    return Image.new('RGBA', (w * SS, h * SS), (0, 0, 0, 0))


def finish(img, w, h):
    return img.resize((w, h), Image.LANCZOS)


def text_center(draw, box, text, color, px, min_px=6):
    x0, y0, x1, y1 = box
    size = px
    while True:
        f = font(size)
        l, t, r, b = draw.textbbox((0, 0), text, font=f)
        if (r - l) <= (x1 - x0) * 0.86 or size <= min_px * SS:
            break
        size -= SS
    draw.text(((x0 + x1 - (r - l)) / 2 - l, (y0 + y1 - (b - t)) / 2 - t), text, font=f, fill=color)


def disc(draw, box, fill, rim=(10, 12, 16, 255)):
    x0, y0, x1, y1 = box
    w = x1 - x0
    draw.ellipse(box, fill=rim)
    inset = max(SS, int(w * 0.06))
    draw.ellipse((x0 + inset, y0 + inset, x1 - inset, y1 - inset), fill=fill)
    # soft top highlight
    hl = tuple(min(255, c + 28) for c in fill[:3]) + (255,)
    draw.chord((x0 + inset, y0 + inset, x1 - inset, y1 - inset), 200, 340, fill=hl)
    draw.ellipse((x0 + inset * 2, y0 + inset * 2, x1 - inset * 2, y1 - inset), fill=fill)


def rounded(draw, box, radius, fill, outline=None, width=0):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


# ---------------------------------------------------------------------------------------------
# Glyph styles

DARK = (38, 41, 48, 255)
LIGHT_TEXT = (236, 238, 242, 255)

XBOX_COLORS = {'A': (108, 196, 52, 255), 'B': (232, 64, 64, 255), 'X': (64, 132, 232, 255),
               'Y': (246, 196, 40, 255)}
PS_SYMBOL = {'A': 'cross', 'B': 'circle', 'X': 'square', 'Y': 'triangle'}
PS_COLORS = {'cross': (126, 170, 232, 255), 'circle': (255, 102, 110, 255),
             'square': (232, 142, 204, 255), 'triangle': (64, 200, 168, 255)}
SWITCH_LABEL = {'A': 'B', 'B': 'A', 'X': 'Y', 'Y': 'X'}  # same position, Nintendo letters
SHOULDER_LABEL = {
    'xbox': {'LB': 'LB', 'RB': 'RB', 'LT': 'LT', 'RT': 'RT'},
    'playstation': {'LB': 'L1', 'RB': 'R1', 'LT': 'L2', 'RT': 'R2'},
    'switch': {'LB': 'L', 'RB': 'R', 'LT': 'ZL', 'RT': 'ZR'},
}

# Keyboard: binding setting for each pad input, and short labels for key names.
KEYBIND = {'A': 'a', 'B': 'b', 'X': 'x', 'Y': 'y', 'LB': 'left_shoulder', 'RB': 'right_shoulder',
           'LT': 'left_trigger', 'RT': 'right_trigger', 'START': 'start', 'BACK': 'back',
           'LS_PRESS': 'lstick_press', 'RS_PRESS': 'rstick_press',
           'LS:Up': 'lstick_up', 'LS:Down': 'lstick_down', 'LS:Left': 'lstick_left', 'LS:Right': 'lstick_right',
           'RS:Up': 'rstick_up', 'RS:Down': 'rstick_down', 'RS:Left': 'rstick_left', 'RS:Right': 'rstick_right'}
KEYBIND_DEFAULTS = {'a': 'Semicolon,Space', 'b': 'Quote,Backspace', 'x': 'L', 'y': 'P', 'left_shoulder': '1',
                    'right_shoulder': '3', 'left_trigger': 'Q,I', 'right_trigger': 'E,O', 'lstick_press': 'F',
                    'rstick_press': 'K', 'back': 'Z,Tab', 'start': 'X,Return', 'lstick_up': 'W',
                    'lstick_down': 'S', 'lstick_left': 'A', 'lstick_right': 'D', 'rstick_up': 'Up',
                    'rstick_down': 'Down', 'rstick_left': 'Left', 'rstick_right': 'Right'}
KEY_SHORT = {'Semicolon': ';', 'Quote': "'", 'Comma': ',', 'Period': '.', 'Slash': '/', 'Backslash': '\\',
             'Minus': '-', 'Plus': '=', 'Backtick': '`', 'LBracket': '[', 'RBracket': ']', 'Space': 'SPACE',
             'Return': 'ENTER', 'NumpadEnter': 'ENTER', 'Backspace': 'BKSP', 'Escape': 'ESC', 'Tab': 'TAB',
             'Delete': 'DEL', 'Insert': 'INS', 'Home': 'HOME', 'End': 'END', 'PageUp': 'PGUP',
             'PageDown': 'PGDN', 'Up': '↑', 'Down': '↓', 'Left': '←', 'Right': '→', 'Shift': 'SHIFT',
             'Control': 'CTRL', 'Ctrl': 'CTRL', 'Alt': 'ALT', 'CapsLock': 'CAPS', 'LMB': 'LMB', 'RMB': 'RMB',
             'MMB': 'MMB', 'Mouse4': 'M4', 'Mouse5': 'M5', 'WheelUp': 'WHL↑', 'WheelDown': 'WHL↓'}


def key_label(chord_list):
    first = (chord_list or '').split(',')[0].strip()
    if not first:
        return '?'
    parts = first.split('+')
    mods = ''.join({'Shift': '⇧', 'Ctrl': '^', 'Control': '^', 'Alt': '⌥'}.get(p, '') for p in parts[:-1])
    key = parts[-1]
    if key.startswith('Numpad') and len(key) == 7:
        key = 'NUM' + key[-1]
    return mods + KEY_SHORT.get(key, key.upper())


class Style:
    def __init__(self, name, binds=None, mouse_rs=False):
        self.name = name
        self.binds = binds or {}
        self.mouse_rs = mouse_rs

    def key(self, token):
        setting = KEYBIND[token]
        return key_label(self.binds.get(setting, KEYBIND_DEFAULTS.get(setting, '')))

    # Face button (A/B/X/Y = Xbox positions) in a w x h image.
    def face(self, button, w, h):
        img = canvas(w, h)
        d = ImageDraw.Draw(img)
        s = min(w, h) * SS
        box = ((w * SS - s) / 2, (h * SS - s) / 2, (w * SS + s) / 2, (h * SS + s) / 2)
        if self.name == 'keyboard':
            return self.keycap(self.key(button), w, h)
        disc(d, box, DARK)
        cx, cy = (box[0] + box[2]) / 2, (box[1] + box[3]) / 2
        if self.name == 'xbox':
            text_center(d, box, button, XBOX_COLORS[button], s * 0.6)
        elif self.name == 'switch':
            text_center(d, box, SWITCH_LABEL[button], LIGHT_TEXT, s * 0.58)
        elif self.name == 'playstation':
            sym = PS_SYMBOL[button]
            col = PS_COLORS[sym]
            r = s * 0.24
            lw = max(SS, int(s * 0.085))
            if sym == 'cross':
                d.line((cx - r, cy - r, cx + r, cy + r), fill=col, width=lw)
                d.line((cx - r, cy + r, cx + r, cy - r), fill=col, width=lw)
            elif sym == 'circle':
                d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=col, width=lw)
            elif sym == 'square':
                d.rectangle((cx - r * 0.9, cy - r * 0.9, cx + r * 0.9, cy + r * 0.9), outline=col, width=lw)
            elif sym == 'triangle':
                pts = [(cx, cy - r * 1.05), (cx + r * 1.05, cy + r * 0.75), (cx - r * 1.05, cy + r * 0.75)]
                d.polygon(pts, outline=col, width=lw)
        return finish(img, w, h)

    # Shoulder (LB/RB) or trigger (LT/RT) in a w x h image.
    def shoulder(self, which, w, h):
        if self.name == 'keyboard':
            return self.keycap(self.key(which), w, h)
        img = canvas(w, h)
        d = ImageDraw.Draw(img)
        W, H = w * SS, h * SS
        label = SHOULDER_LABEL[self.name][which]
        if which in ('LB', 'RB'):
            box = (SS, H * 0.12, W - SS, H * 0.88)
            rounded(d, box, (box[3] - box[1]) / 2, (14, 16, 20, 255))
            rounded(d, (box[0] + SS * 1.5, box[1] + SS * 1.5, box[2] - SS * 1.5, box[3] - SS * 1.5),
                    (box[3] - box[1]) / 2 - SS, DARK)
            text_center(d, box, label, LIGHT_TEXT, (box[3] - box[1]) * 0.62)
        else:
            # trigger: rounded top, narrower bottom
            bw = W * 0.62
            x0 = (W - bw) / 2
            box = (x0, H * 0.06, x0 + bw, H * 0.94)
            rounded(d, box, bw * 0.38, (14, 16, 20, 255))
            rounded(d, (box[0] + SS * 1.5, box[1] + SS * 1.5, box[2] - SS * 1.5, box[3] - SS * 1.5),
                    bw * 0.34, DARK)
            text_center(d, box, label, LIGHT_TEXT, bw * 0.42)
        return finish(img, w, h)

    # Start / Back.
    def menu(self, which, w, h):
        if self.name == 'keyboard':
            return self.keycap(self.key(which), w, h)
        img = canvas(w, h)
        d = ImageDraw.Draw(img)
        W, H = w * SS, h * SS
        if self.name == 'switch':
            s = min(W, H) * 0.9
            box = ((W - s) / 2, (H - s) / 2, (W + s) / 2, (H + s) / 2)
            disc(d, box, DARK)
            text_center(d, box, '+' if which == 'START' else '−', LIGHT_TEXT, s * 0.75)
            return finish(img, w, h)
        box = (SS, H * 0.16, W - SS, H * 0.84)
        rounded(d, box, (box[3] - box[1]) / 2, (14, 16, 20, 255))
        rounded(d, (box[0] + SS * 1.5, box[1] + SS * 1.5, box[2] - SS * 1.5, box[3] - SS * 1.5),
                (box[3] - box[1]) / 2 - SS, DARK)
        cx, cy = W / 2, H / 2
        lw = max(SS, int(H * 0.07))
        if self.name == 'xbox':
            if which == 'START':  # menu: three lines
                for k in (-1, 0, 1):
                    y = cy + k * H * 0.13
                    d.line((cx - W * 0.16, y, cx + W * 0.16, y), fill=LIGHT_TEXT, width=lw)
            else:  # view: two overlapping windows
                r = H * 0.17
                d.rectangle((cx - r * 1.3, cy - r * 0.9, cx + r * 0.5, cy + r * 0.5), outline=LIGHT_TEXT, width=lw)
                d.rectangle((cx - r * 0.5, cy - r * 0.5, cx + r * 1.3, cy + r * 0.9), fill=DARK,
                            outline=LIGHT_TEXT, width=lw)
        else:  # playstation: options / create
            text_center(d, box, 'OPTIONS' if which == 'START' else 'CREATE', LIGHT_TEXT, H * 0.3, min_px=5)
        return finish(img, w, h)

    def keycap(self, label, w, h):
        img = canvas(w, h)
        d = ImageDraw.Draw(img)
        W, H = w * SS, h * SS
        box = (SS, SS, W - SS, H - SS)
        rad = min(W, H) * 0.18
        rounded(d, box, rad, (18, 20, 24, 255))
        rounded(d, (box[0] + SS, box[1] + SS, box[2] - SS, box[3] - SS * 2.5), rad * 0.85, (226, 229, 235, 255))
        text_center(d, (box[0], box[1], box[2], box[3] - SS * 1.5), label, (24, 26, 32, 255),
                    min(H * 0.55, W * 0.6))
        return finish(img, w, h)

    def mouse(self, w, h, arrows=''):
        img = canvas(w, h)
        d = ImageDraw.Draw(img)
        W, H = w * SS, h * SS
        mw, mh = W * 0.42, H * 0.7
        box = ((W - mw) / 2, (H - mh) / 2, (W + mw) / 2, (H + mh) / 2)
        rounded(d, box, mw * 0.48, (226, 229, 235, 255), outline=(18, 20, 24, 255), width=SS * 2)
        d.line(((box[0] + box[2]) / 2, box[1], (box[0] + box[2]) / 2, box[1] + mh * 0.38), fill=(18, 20, 24, 255),
               width=SS * 2)
        d.line((box[0], box[1] + mh * 0.38, box[2], box[1] + mh * 0.38), fill=(18, 20, 24, 255), width=SS * 2)
        f = font(H * 0.2)
        for a in arrows:
            pos = {'↑': (W / 2, H * 0.08), '↓': (W / 2, H * 0.92), '←': (W * 0.1, H / 2), '→': (W * 0.9, H / 2)}[a]
            l, t, r, b = d.textbbox((0, 0), a, font=f)
            d.text((pos[0] - (r - l) / 2 - l, pos[1] - (b - t) / 2 - t), a, font=f, fill=LIGHT_TEXT)
        return finish(img, w, h)

    # Keyboard: a cluster of keys for a stick direction set ("LS:LeftRightUpDown").
    def stick_keys(self, token, w, h):
        stick, dirs = token.split(':')
        if stick == 'RS' and self.mouse_rs:
            arrows = ''.join(a for name, a in (('Up', '↑'), ('Down', '↓'), ('Left', '←'), ('Right', '→'))
                             if name in dirs)
            return self.mouse(w, h, arrows)
        has = {k: k in dirs for k in ('Up', 'Down', 'Left', 'Right')}
        cells = []  # (col, row, token)
        if has['Left'] or has['Right'] or (has['Up'] and has['Down']):
            bottom = [c for c in ('Left', 'Down', 'Right') if has[c]]
            if has['Up'] and has['Down'] and not (has['Left'] or has['Right']):
                cells = [(0, 0, 'Up'), (0, 1, 'Down')]
                cols, rows = 1, 2
            else:
                cols = 3 if (has['Left'] and has['Right']) else 2
                if not has['Down'] and has['Left'] and has['Right']:
                    cols = 2
                rows = 2 if has['Up'] else 1
                order = [c for c in ('Left', 'Down', 'Right') if has[c]]
                cols = len(order)
                cells = [(i, rows - 1, c) for i, c in enumerate(order)]
                if has['Up']:
                    cells.append(((cols - 1) / 2, 0, 'Up'))
        else:
            only = 'Up' if has['Up'] else 'Down'
            cells = [(0, 0, only)]
            cols, rows = 1, 1
        img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
        cell = min(w / cols, h / rows) * 0.98
        ox = (w - cell * cols) / 2
        oy = (h - cell * rows) / 2
        for col, row, name in cells:
            cap = self.keycap(self.key(f'{stick}:{name}'), max(6, int(cell)), max(6, int(cell)))
            img.alpha_composite(cap, (int(ox + col * cell), int(oy + row * cell)))
        return img


# ---------------------------------------------------------------------------------------------
# Composite images: cut at transparent columns, replace the button parts.

COMPOSITES = {
    'A_LongTackle.tga': {0: 'A'},
    'A_ShortTackle.tga': {0: 'A'},
    'RTplusA_xbox.tga': {0: 'RT', -1: 'A'},
    'RTplusY_xbox.tga': {0: 'RT', -1: 'Y'},
    'ThumbstickLS_LeftRightDown_or_A.tga': {0: 'LS:LeftRightDown', -1: 'A'},
    'ThumbstickRS_LeftRight_or_XB.tga': {0: 'RS:LeftRight', -2: 'X', -1: 'B'},
    'Thumbstick_Up_or_X.tga': {0: 'RS:Up', -1: 'X'},
    'Thumbstick_Up_LongTackle.tga': {0: 'RS:Up'},
    'Thumbstick_Up_ShortTackle.tga': {0: 'RS:Up'},
}

# Single stick images the keyboard set replaces with keys.
STICK_IMAGES = {
    'Thumbstick_LS_Up.tga': 'LS:Up', 'ThumbstickLS_LeftRight.tga': 'LS:LeftRight',
    'ThumbstickLS_LeftRightUpDown.tga': 'LS:LeftRightUpDown', 'ThumbstickLS_UpDown.tga': 'LS:UpDown',
    'ThumbstickLS_LeftRightDown.tga': 'LS:LeftRightDown', 'ThumbstickRS_LeftRight.tga': 'RS:LeftRight',
    'ThumbstickRS_LeftRightUpDown.tga': 'RS:LeftRightUpDown', 'ThumbstickRS_UpDown.tga': 'RS:UpDown',
    'ThumbstickRS_Down.tga': 'RS:Down', 'Thumbstick_RS_down.tga': 'RS:Down', 'Thumbstick_Up.tga': 'RS:Up',
}


def segments(img):
    a = np.array(img)[:, :, 3]
    cols = a.max(axis=0) > 20
    segs, x = [], 0
    while x < len(cols):
        if cols[x]:
            s = x
            while x < len(cols) and cols[x]:
                x += 1
            segs.append([s, x])
        else:
            x += 1
    return segs


def token_image(style, token, w, h):
    if token in ('A', 'B', 'X', 'Y'):
        return style.face(token, w, h)
    if token in ('LB', 'RB', 'LT', 'RT'):
        return style.shoulder(token, w, h)
    if ':' in token:
        return style.stick_keys(token, w, h) if style.name == 'keyboard' else None
    return None


def rebuild_composite(style, img, mapping):
    out = img.copy()
    segs = segments(img)
    a = np.array(img)[:, :, 3]
    for idx, token in mapping.items():
        if not segs or abs(idx) > len(segs) or (idx >= 0 and idx >= len(segs)):
            continue
        x0, x1 = segs[idx]
        rows = np.where(a[:, x0:x1].max(axis=1) > 20)[0]
        y0, y1 = int(rows.min()), int(rows.max()) + 1
        w, h = x1 - x0, y1 - y0
        new = token_image(style, token, w, h)
        if new is None:
            continue
        clear = Image.new('RGBA', (w, h), (0, 0, 0, 0))
        out.paste(clear, (x0, y0))
        out.alpha_composite(new, (x0, y0))
    return out


# ---------------------------------------------------------------------------------------------


def load_config(path):
    binds, mouse = {}, False
    if not path or not os.path.exists(path):
        return binds, mouse
    try:
        import tomllib
        with open(path, 'rb') as f:
            cfg = tomllib.load(f)
        hid = cfg.get('hid', {})
        for k, v in hid.items():
            if k.startswith('keybind_'):
                binds[k[len('keybind_'):]] = str(v)
        mouse = bool(hid.get('mnk_mouse', False))
    except Exception as e:  # a broken config must not stop the game
        print('config not read:', e, file=sys.stderr)
    return binds, mouse


def build(set_name, archive, binds, mouse_rs):
    style = Style(set_name, binds, mouse_rs)
    files = {}

    def put(name, img):
        files[name] = tga_bytes(img)

    for b in 'ABXY':
        name = BUTTONS + f'Button_{b}.tga'
        if name in archive.index:
            w, h = archive.image(name).size
            put(name, style.face(b, w, h))
        special = CONTROLS + f'Button_{b}_Special.tga'
        if special in archive.index:
            w, h = archive.image(special).size
            put(special, style.face(b, w, h))
    for which in ('LB', 'RB', 'LT', 'RT'):
        name = BUTTONS + f'{which}_xbox.tga'
        if name in archive.index:
            w, h = archive.image(name).size
            put(name, style.shoulder(which, w, h))
    for which, fname in (('START', 'Start.tga'), ('BACK', 'Back.tga')):
        name = BUTTONS + fname
        if name in archive.index:
            w, h = archive.image(name).size
            put(name, style.menu(which, w, h))
    # Stick presses.
    for which, fname, ps in (('LS_PRESS', 'LS_press_Xbox.tga', 'Thumbstick_L3.tga'),
                             ('RS_PRESS', 'RS_press_Xbox.tga', 'Thumbstick_R3.tga')):
        name = BUTTONS + fname
        if name not in archive.index:
            continue
        if set_name == 'playstation' and BUTTONS + ps in archive.index:
            files[name] = tga_bytes(archive.image(BUTTONS + ps))
        elif set_name == 'keyboard':
            setting = KEYBIND[which]
            if not binds.get(setting, KEYBIND_DEFAULTS.get(setting, '')).strip():
                continue  # not bound: keep the original stick image
            w, h = archive.image(name).size
            put(name, style.keycap(style.key(which), w, h))
    # Keyboard: stick images become keys (or the mouse).
    if set_name == 'keyboard':
        for fname, token in STICK_IMAGES.items():
            name = BUTTONS + fname
            if name in archive.index:
                w, h = archive.image(name).size
                put(name, style.stick_keys(token, w, h))
    # Composite prompts.
    for fname, mapping in COMPOSITES.items():
        for folder in (CONTROLS, BUTTONS):
            name = folder + fname
            if name in archive.index:
                put(name, rebuild_composite(style, archive.image(name), mapping))
    # PlayStation: the game still has the PS3 controls diagram, same size and format.
    if set_name == 'playstation':
        xbox, ps3 = CONTROLS + 'BBV_Controls_Xbox_default.dds', CONTROLS + 'BBV_Controls_PS3_default.dds'
        if xbox in archive.index and ps3 in archive.index:
            files[xbox] = archive.read(ps3)
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('set', choices=['xbox', 'playstation', 'switch', 'keyboard'])
    ap.add_argument('out_dir')
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument('--game', default=os.path.join(here, '..', 'game'))
    ap.add_argument('--config', default='')
    ap.add_argument('--preview', default='', help='also write a PNG contact sheet here')
    args = ap.parse_args()
    archive = Archive(args.game)
    binds, mouse = load_config(args.config)
    files = build(args.set, archive, binds, mouse)
    write_pack(args.out_dir, files)
    if args.preview:
        imgs = [(n, Image.open(io.BytesIO(d))) for n, d in sorted(files.items()) if n.endswith('.tga')]
        cell_w, cell_h = 180, 80
        cols = 5
        rows = (len(imgs) + cols - 1) // cols
        sheet = Image.new('RGBA', (cols * cell_w, rows * cell_h), (32, 48, 80, 255))
        d = ImageDraw.Draw(sheet)
        f = ImageFont.truetype(FONT_BOLD, 9)
        for i, (n, im) in enumerate(imgs):
            x, y = (i % cols) * cell_w, (i // cols) * cell_h
            sheet.alpha_composite(im.convert('RGBA'), (x + 4, y + 4))
            d.text((x + 4, y + cell_h - 12), n.split('\\')[-1], font=f, fill=(200, 210, 230, 255))
        sheet.save(args.preview)
    print(f'{len(files)} images -> {args.out_dir}')


if __name__ == '__main__':
    main()
