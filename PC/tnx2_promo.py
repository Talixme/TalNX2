"""A picture to show a trainer in a forum: the game, how many cheats, and all of their names."""
import colorsys
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MARGIN, GAP, COLUMN, BAND = 80, 40, 350, 120
ICON, MELT, SPACE, LEAST_HEIGHT = 780, 210, 160, 1080  # how large the icon is, and how far it and the picture melt into the rest. SPACE is between the names and the icon
COLORS = ("Light", "Dark")


def load_pillow():
    """It isn't needed for anything else, so it's only installed when somebody makes a picture."""
    try:
        import PIL.Image  # noqa: F401
        return
    except ImportError:
        options = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
        done = subprocess.run([sys.executable, "-m", "pip", "install", "-q", "pillow"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **options)
    import importlib
    importlib.invalidate_caches()
    try:
        import PIL.Image  # noqa: F401
    except ImportError:
        raise RuntimeError("Can't install Pillow, which draws the picture%s. Run: py -m pip install pillow" % (" (pip error %d)" % done.returncode if done.returncode else "")) from None


def open_picture(path):
    from PIL import Image, ImageOps, UnidentifiedImageError
    try:
        with Image.open(path) as image:
            if image.width * image.height > 60_000_000:
                raise ValueError("This picture is too large")
            return ImageOps.exif_transpose(image).convert("RGB")
    except UnidentifiedImageError:
        raise ValueError("This file isn't a picture that can be used") from None


def find_icon(program, folder, client=None):
    """The icon of a title, from this PC or from what nx2-flow keeps on the console. None if there isn't one."""
    import tnx2_core as core
    if not program or len(program) != 16:
        return None
    path = os.path.join(folder, program.upper() + ".jpg")
    try:
        return open_picture(path)
    except (OSError, ValueError):
        pass
    if not client:
        return None
    try:
        data = client.read_file("/nx2-flow/cache/%s.jpg" % program.lower())
        os.makedirs(folder, exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return open_picture(path)
    except (core.TalError, OSError, ValueError):
        return None


def crop(image, size, zoom=1.0, x=0.5, y=0.5):
    """The part that fills size. x and y say which one, from 0 to 1."""
    from PIL import Image
    scale = min(image.width / size[0], image.height / size[1]) / max(1.0, zoom)
    w, h = size[0] * scale, size[1] * scale
    left, top = (image.width - w) * min(1, max(0, x)), (image.height - h) * min(1, max(0, y))
    return image.resize(size, Image.Resampling.LANCZOS, box=(left, top, left + w, top + h))


def find_hue(image):
    """The color that stands out most in the picture, 0 to 1."""
    small = image.resize((96, 54))
    parts = [0.0] * 36
    pixels = small.tobytes()
    for i in range(0, len(pixels), 3):
        h, s, v = colorsys.rgb_to_hsv(*(c / 255 for c in pixels[i:i + 3]))
        parts[int(h * 36) % 36] += (s * v) ** 2
    if max(parts) < 1:
        return 0.6  # it's almost gray
    best = max(range(36), key=lambda i: parts[i] + 0.6 * (parts[i - 1] + parts[(i + 1) % 36]))
    return (best + 0.5) / 36


def _light(color):
    r, g, b = (c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in (c / 255 for c in color))
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
    a, b = sorted((_light(a), _light(b)))
    return (b + 0.05) / (a + 0.05)


def _color(hue, lightness, saturation):
    return tuple(round(c * 255) for c in colorsys.hls_to_rgb(hue, lightness, saturation))


def _readable(hue, saturation, background, least, darker):
    """The strongest shade of this color that can still be read there."""
    for step in range(100):
        color = _color(hue, 0.5 - step / 200 if darker else 0.5 + step / 200, saturation)
        if contrast(color, background) >= least:
            return color
    return (0, 0, 0) if darker else (255, 255, 255)


def make_colors(hue, dark):
    band = _readable(hue, 0.72, (255, 255, 255), 5, True)
    if dark:
        page = _color(hue, 0.085, 0.35)
        return {"page": page, "text": (240, 242, 245), "dim": _readable(hue, 0.12, page, 6, False), "head": _readable(hue, 0.75, page, 7, False), "band": band, "line": _color(hue, 0.2, 0.25), "mark": (255, 160, 64)}
    page = _color(hue, 0.965, 0.35)
    return {"page": page, "text": _color(hue, 0.09, 0.4), "dim": _readable(hue, 0.15, page, 5.5, True), "head": _readable(hue, 0.75, page, 5.5, True), "band": band, "line": _color(hue, 0.85, 0.25), "mark": (196, 78, 0)}


def _wrap(text, font, width):
    lines = [""]
    for word in text.split():
        longer = (lines[-1] + " " + word).strip()
        if font.getlength(longer) <= width or not lines[-1]:
            lines[-1] = longer
        else:
            lines.append(word)
    return lines


def _group(trainer):
    """[(group, [(name, changes the save)])]"""
    cheats, groups = trainer.cheats, {}
    for cheat in cheats:
        top, permanent = cheat, cheat.changes_save
        while top.parent >= 0:
            top = cheats[top.parent]
            permanent |= top.changes_save
        groups.setdefault(top.group or "Cheats", []).append((cheat.name, permanent))
    return list(groups.items())


def _flow(blocks, count, may_split):
    """blocks: [(heading height, [item heights], space above)]. Fills the columns from left to right, all as short as they can be. [[(block, first, last)]]"""
    def fill(most):
        columns, used = [[]], 0
        for i, (head, items, space) in enumerate(blocks):
            first = 0
            while first < len(items):
                above = space if columns[-1] else 0
                left, last = most - used - above - head, first
                while last < len(items) and items[last] <= left:
                    left -= items[last]
                    last += 1
                # one line alone at the end or the start of a column looks lost
                if last < len(items) and (not may_split or last - first < 2 or len(items) - last < 2):
                    last = len(items) - 2 if may_split and last - first >= 4 and len(items) - last < 2 else first
                if last == first:
                    if not columns[-1] or len(columns) == count:
                        return None
                    columns.append([])
                    used = 0
                    continue
                columns[-1].append((i, first, last))
                used += above + head + sum(items[first:last])
                first = last
        return columns
    low, high = 1, sum(h + sum(items) + space for h, items, space in blocks)
    while low < high:
        middle = (low + high) // 2
        if fill(middle):
            high = middle
        else:
            low = middle + 1
    return low, fill(low)


def _fade(size, left=0, top=0, bottom=0):
    """A mask that is clear at these edges, and gets solid over that many pixels."""
    from PIL import Image, ImageChops

    def ramp(length, start, end):
        out = bytearray()
        for i in range(length):
            part = min(1.0, (i + 0.5) / start if start else 1.0, (length - i - 0.5) / end if end else 1.0)
            out.append(round(255 * part * part * (3 - 2 * part)))
        return bytes(out)
    across = Image.frombytes("L", (size[0], 1), ramp(size[0], left, 0)).resize(size)
    down = Image.frombytes("L", (1, size[1]), ramp(size[1], top, bottom)).resize(size)
    return ImageChops.multiply(across, down)


def _paint_art(image, box, side, icon, picture, zoom, x, y):
    """The icon, side pixels large, at the top and the picture below it, without an edge between them and the page. Says where the picture is"""
    from PIL import Image, ImageFilter
    left, top, right, bottom = box
    size = right - left, bottom - top
    back = icon or picture
    # what is behind both: the same colors, but nothing that can be made out
    soft = crop(back, (size[0] // 8, size[1] // 8)).filter(ImageFilter.GaussianBlur(9)).resize(size, Image.Resampling.BICUBIC)
    where = None
    if icon:
        if picture:
            start = side - MELT
            where = (left, top + start, right, bottom)
            part = crop(picture, (size[0], size[1] - start), zoom, x, y)
            soft.paste(part, (0, start), _fade(part.size, top=MELT))
        large = icon.resize((side, side), Image.Resampling.LANCZOS)
        soft.paste(large, (size[0] - side, 0), _fade(large.size, left=MELT // 2, bottom=MELT if picture else 0))
    else:
        where = box
        soft = crop(picture, size, zoom, x, y)
    image.paste(soft, (left, top), _fade(size, left=MELT))
    return where


def render(trainer, picture=None, zoom=1.0, x=0.5, y=0.5, colors="Light", icon=None):
    """picture and icon: from open_picture. Without them it's only text. .info["picture"] is where the picture is, or None"""
    from PIL import Image, ImageDraw, ImageFont
    if not trainer.cheats or not trainer.title.strip():
        raise ValueError("The trainer needs a title and cheats first")

    def font(name, size):
        return ImageFont.truetype(os.path.join(HERE, "fonts", name + ".ttf"), size)
    title_name, bold, normal = "BricolageGrotesque_800ExtraBold", "Figtree_800ExtraBold", "Figtree_600SemiBold"
    c = make_colors(find_hue(picture or icon) if picture or icon else 0.6, colors == "Dark")
    details = [d for d in (("Build ID", trainer.build), ("Title ID", trainer.program), ("Version", trainer.version)) if d[1]]
    details_font, item_font, head_font = font(normal, 28), font(normal, 30), font(bold, 36)
    line, item_gap, head_height, space = 36, 9, 58, 38
    groups = _group(trainer)
    lines = [[_wrap(name, item_font, COLUMN - (30 if mark else 0)) for name, mark in items] for _, items in groups]
    blocks = [(head_height, [len(l) * line + item_gap for l in item], space) for item in lines]
    has_marks = any(mark for _, items in groups for _, mark in items)
    # "Game - Edition" has its own line for the edition
    parts = [p.strip() for p in trainer.title.split(" - ") if p.strip()]

    # wider with more cheats, so that it never stands upright
    for columns in range(3, 12):
        inner = columns * COLUMN + (columns - 1) * GAP
        for size in range(132, 56, -4):
            title_font = font(title_name, size)
            title = [text for part in parts for text in _wrap(part, title_font, inner)]
            if len(title) <= 2 and all(title_font.getlength(text) <= inner for text in title):
                break
        title_step = round(size * 1.02)
        list_height, flow = _flow(blocks, columns, True)
        whole = _flow(blocks, columns, False)
        if whole[1] and whole[0] <= list_height * 1.2:
            list_height, flow = whole
        details_top = 56 + title_step * len(title) + 26
        list_top = details_top + (78 if details else 16)
        height = max(LEAST_HEIGHT, list_top + list_height + 86 + BAND)
        # the icon alone is as high as the page
        side = 0 if not picture and not icon else ICON if picture else height - BAND
        space_right = SPACE if picture else SPACE - 50
        width = MARGIN + inner + (side + space_right if side else MARGIN)
        # the names get more room than the picture
        if width >= height * 1.5 and (not side or inner >= side * 1.2 or len(flow) < columns):
            break
    image = Image.new("RGB", (width, height), c["page"])
    if picture or icon:
        image.info["picture"] = _paint_art(image, (width - side - space_right + 20, 0, width, height - BAND), side, icon, picture, zoom, x, y)
    draw = ImageDraw.Draw(image)

    for i, text in enumerate(title):
        draw.text((MARGIN - 4, 56 + i * title_step + title_step // 2), text, font=title_font, fill=c["text"], anchor="lm")
    at = MARGIN
    for name, value in details:
        draw.text((at, details_top), name, font=details_font, fill=c["dim"])
        at += details_font.getlength(name) + 10
        draw.text((at, details_top), value, font=details_font, fill=c["text"])
        at += details_font.getlength(value) + 44

    for number, column in enumerate(flow):
        left, y_now = MARGIN + number * (COLUMN + GAP), list_top
        for place, (block, first, last) in enumerate(column):
            y_now += space if place else 0
            draw.text((left, y_now), groups[block][0], font=head_font, fill=c["head"])
            rule = y_now + head_height - 11
            draw.rectangle((left, rule, left + COLUMN, rule + 2), fill=c["line"])
            y_now += head_height
            for i in range(first, last):
                for text in lines[block][i]:
                    draw.text((left, y_now), text, font=item_font, fill=c["text"])
                    y_now += line
                if groups[block][1][i][1]:
                    _dot(image, left + item_font.getlength(lines[block][i][-1]) + 18, y_now - line * 0.46, c)
                y_now += item_gap

    at, middle = MARGIN, height - BAND - 40
    if has_marks:
        _dot(image, at + 8, middle, c)
        draw.text((at + 28, middle), "Changes the save forever", font=details_font, fill=c["dim"], anchor="lm")
        at += 28 + details_font.getlength("Changes the save forever") + 44
    draw.text((at, middle), "Offline only", font=details_font, fill=c["dim"], anchor="lm")

    draw.rectangle((0, height - BAND, width, height), fill=c["band"])
    number_font, band_font, made_font = font(title_name, 92), font(title_name, 50), font(normal, 34)
    middle, amount = height - BAND // 2, len(trainer.cheats)
    draw.text((MARGIN, middle), str(amount), font=number_font, fill="white", anchor="lm")
    draw.text((MARGIN + number_font.getlength(str(amount)) + 20, middle), "%s for Switch 2" % ("cheat" if amount == 1 else "cheats"), font=band_font, fill="white", anchor="lm")
    draw.text((width - 56, middle), "Made %swith TalNX2" % ("by %s " % trainer.author if trainer.author else ""), font=made_font, fill="white", anchor="rm")
    return image


def _dot(image, x, y, colors):
    """Smooth, which Pillow's own circles aren't."""
    from PIL import Image, ImageDraw
    mask = Image.new("L", (64, 64))
    ImageDraw.Draw(mask).ellipse((0, 0, 63, 63), fill=255)
    mask = mask.resize((16, 16), Image.Resampling.LANCZOS)
    image.paste(colors["mark"], (round(x - 8), round(y - 8)), mask)


def save(image, path):
    if path.lower().endswith(".png"):
        image.save(path, optimize=True)
    else:
        image.save(path, quality=93, subsampling=0, optimize=True)
