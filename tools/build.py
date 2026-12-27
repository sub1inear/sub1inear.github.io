#!/usr/bin/env python3
"""Builds the OS image and the website that boots it.

    python tools/build.py            -> build/sub1inear.img and _site/
    python tools/build.py --serve    -> the same, then http://localhost:8000

Needs clang, ld.lld and Pillow. Every blog/*.md is published; blog/drafts/ is not.
"""
import calendar, functools, gzip, hashlib, http.server, math, re, shutil, struct, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageOps

ROOT = Path(__file__).resolve().parent.parent
OUT, SITE = ROOT / "build", ROOT / "_site"
HOME = "/home/sub1inear"
CFLAGS = ("--target=i686-unknown-none-elf -march=i686 -std=c11 -O2 -ffreestanding -fno-pic -fno-stack-protector "
          "-fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables -mno-sse -mno-mmx -Wall -Wextra -Werror").split()

def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", check=True).stdout

# ---- fonts ------------------------------------------------------------------
ASCII = "".join(map(chr, range(32, 127)))
# Order matters: glyph numbers continue after ASCII. Mirrored in fonts.h.
EXTRA = "²√→←↑↓✓✗•·–—‘’“”…█▌░▒▓─│┌┐└┘├┤┬┴┼▲▼●○×≤≥∞□≈⋮⌂üäößéèàçñ♪↻★☆"
FONTS = [("Regular", 8, 18, 13.34), ("Bold", 8, 18, 13.34), ("Bold", 12, 26, 20)]  # text, bold, heading
SCALES = [4, 5, 6, 7, 8, 10, 12]  # quarters: 100% to 300%, also in web/index.html

DRAWN = "↻★☆♪"
def draw_icon(ch, pw, ph):
    """Icons that the font lacks, drawn large and shrunk so that they are as smooth as letters."""
    k = 16
    w, h = pw * k, ph * k
    im = Image.new("L", (w, h))
    d, cx, cy = ImageDraw.Draw(im), w / 2, h / 2
    if ch == "↻":
        r, thick, end = w * 0.40, w * 0.13, math.radians(305)
        d.arc((cx - r - thick / 2, cy - r - thick / 2, cx + r + thick / 2, cy + r + thick / 2), 20, 312, 255, round(thick))
        x, y, side = cx + r * math.cos(end), cy + r * math.sin(end), w * 0.24
        along, out = (-math.sin(end), math.cos(end)), (math.cos(end), math.sin(end))
        d.polygon([(x + along[0] * side * 1.3, y + along[1] * side * 1.3), (x + out[0] * side, y + out[1] * side), (x - out[0] * side, y - out[1] * side)], 255)
    elif ch == "♪":
        top, base, x, thick = cy - w * 0.62, cy + w * 0.42, cx + w * 0.02, w * 0.13
        d.ellipse((x + thick - w * 0.42, base - w * 0.15, x + thick, base + w * 0.17), 255)
        d.rectangle((x, top, x + thick, base), 255)
        d.polygon([(x, top), (x + thick, top), (x + w * 0.42, top + w * 0.36), (x + w * 0.36, top + w * 0.66), (x + w * 0.29, top + w * 0.47), (x + thick, top + w * 0.33)], 255)
    else:
        star = lambda r: [(cx + r * f * math.sin(i * math.pi / 5), cy + w * 0.03 - r * f * math.cos(i * math.pi / 5)) for i in range(10) for f in [0.45 if i % 2 else 1]]
        d.polygon(star(w * 0.52), 255)
        if ch == "☆":
            d.polygon(star(w * 0.33), 0)
    return im.resize((pw, ph), Image.BOX)

def build_fonts():
    """Blob: per scale and font, u32 w, h, real w, real h, offset per glyph; then 4-bit coverage."""
    made, sources = OUT / "fonts.bin", [Path(__file__), *(ROOT / "tools/font").glob("*.ttf")]
    if made.exists() and (OUT / "fonts.h").exists() and made.stat().st_mtime > max(s.stat().st_mtime for s in sources):
        return
    glyphs = ASCII + EXTRA
    for weight in {weight for weight, *_ in FONTS}: # a font draws a box for what it does not have
        font = ImageFont.truetype(str(ROOT / f"tools/font/JetBrainsMono-{weight}.ttf"), 40)
        box = bytes(font.getmask("\uffff"))
        missing = [ch for ch in glyphs if ch not in DRAWN and bytes(font.getmask(ch)) == box]
        assert not missing, f"not in the {weight} font: {missing}"
    head_size = len(SCALES) * len(FONTS) * (4 + len(glyphs)) * 4
    head, bits, seen = b"", bytearray(), {}
    for scale in SCALES:
        for weight, w, h, size in FONTS:
            pw, ph = w * scale // 4, -(-h * scale // 4)
            font = ImageFont.truetype(str(ROOT / f"tools/font/JetBrainsMono-{weight}.ttf"), size * scale / 4)
            ascent, descent = font.getmetrics()
            head += struct.pack("<4I", w, h, pw, ph)
            for ch in glyphs:
                if ch in DRAWN:
                    im = draw_icon(ch, pw, ph)
                else:
                    im = Image.new("L", (pw, ph))
                    ImageDraw.Draw(im).text((0, (ph - ascent - descent) // 2), ch, 255, font=font)
                px = [(p + 8) // 17 for p in im.tobytes()]
                rows = [px[y * pw:(y + 1) * pw] + [0] for y in range(ph)]
                data = bytes(row[x] | row[x + 1] << 4 for row in rows for x in range(0, pw, 2))
                if data not in seen:
                    seen[data] = head_size + len(bits)
                    bits += data
                head += struct.pack("<I", seen[data])
    assert len(head) == head_size
    (OUT / "fonts.bin").write_bytes(head + bits)
    codes = ", ".join(hex(ord(c)) for c in EXTRA)
    (OUT / "fonts.h").write_text(f"#define NGLYPHS {len(glyphs)}\n#define NFONTS {len(FONTS)}\n"
                                 f"static const unsigned short extra_glyphs[] = {{{codes}}};\n"
                                 f"static const unsigned char font_scales[] = {{{', '.join(map(str, SCALES))}}};\n")

# ---- images -------------------------------------------------------------------
def convert_image(path, show=440, max_frames=110):
    """Header u16 w,h,frames,delay_ms,bpp,colors,show_w,show_h; u32 palette[]; pixels.
    Pictures keep up to twice the pixels they are shown at, for sharp screens."""
    im = Image.open(path)
    n = getattr(im, "n_frames", 1)
    if n > 1:  # Arduboy captures: two colours, 1 bit per pixel
        step = 4 if n < 1000 else 5
        first = 0 if n < 1000 else n // 3
        frames, delay = b"", im.info.get("duration", 20) * step
        picks = range(first, min(n, first + step * max_frames), step)
        for i in picks:
            im.seek(i)
            frames += im.convert("L").point(lambda p: 255 * (p > 127)).convert("1").tobytes()
        return struct.pack("<8H2I", *im.size, len(picks), delay, 1, 2, *im.size, 0x0b0c0f, 0xf5f5f5) + frames
    if im.mode == "RGBA":
        im = Image.alpha_composite(Image.new("RGBA", im.size, "white"), im)
    im = im.convert("RGB")
    im.thumbnail((show * 2, show * 2), Image.LANCZOS)
    fit = min(1, show / max(im.size))
    shown = [round(v * fit) for v in im.size]
    gray = path.suffix == ".png"
    if gray:  # diagrams: invert so they suit a dark page
        im = ImageOps.invert(im.convert("L")).point(lambda p: 0x1f + p * 0xc8 // 255).convert("RGB")
    im = im.quantize(16 if gray else 96)
    pal = im.getpalette()
    k = len(pal) // 3
    colors = [pal[i * 3] << 16 | pal[i * 3 + 1] << 8 | pal[i * 3 + 2] for i in range(k)]
    return struct.pack("<8H", *im.size, 1, 0, 8, k, *shown) + struct.pack(f"<{k}I", *colors) + im.tobytes()

# ---- posts ----------------------------------------------------------------------
IMG = re.compile(r'<img src="[^"]*/([\w-]+)\.\w+"(?: alt="([^"]*)")?[^>]*>')
VIDEO = re.compile(r'<video controls>\s*<source src="([^"]+)"[^>]*>\s*</video>')
IFRAME = re.compile(r'<iframe src="([^"]+)" title="?([^">]*)"?[^>]*></iframe>')

def convert_post(path):
    """Front matter and HTML embeds become the small dialect ui_markdown() draws."""
    src = path.read_text(encoding="utf-8")
    y, m, d, slug = re.match(r"(\d+)-(\d+)-(\d+)-(.+)", path.stem).groups()
    date = f"{y}-{int(m):02}-{int(d):02}"
    front, body = re.match(r"---\n(.*?)\n---\n(.*)", src, re.S).groups()
    title = re.search(r'title: "(.*)"', front)[1]
    body = IMG.sub(lambda t: f"!img {t[1]}|{t[2] or ''}", body)
    body = VIDEO.sub(lambda t: f"!url {t[1]}|Watch {t[1].split('/')[-1]}", body)
    body = re.sub(r'<iframe [^>]*title="Ardudemon"[^>]*></iframe>', "!app ardudemon|Play ArduDemon", body)
    body = IFRAME.sub(lambda t: f"!url {t[1]}|Open {t[2]}", body)
    body = body.replace("\t", "    ").replace("’", "'")
    text = f"# {title}\n*{date}*\n\n{body.strip()}\n"
    return dict(slug=slug, date=date, url=f"{y}/{int(m):02}/{int(d):02}/{slug}.html", title=title, text=text)

def published_posts():
    return sorted(map(convert_post, (ROOT / "blog").glob("*.md")), key=lambda p: (p["date"], p["slug"]))

# ---- root filesystem --------------------------------------------------------------
def build_rootfs(posts):
    files, now = {}, int(time.time())
    for p in sorted((ROOT / "rootfs").rglob("*")):
        if p.is_file():
            files["/" + p.relative_to(ROOT / "rootfs").as_posix()] = (now, p.read_text(encoding="utf-8").encode())
    for p in (ROOT / "user/tests").iterdir():
        files[f"/usr/share/tests/{p.name}"] = (now, p.read_text(encoding="utf-8").encode())
    # For the C compiler: headers, the library, and its own source.
    for p in (ROOT / "user/include").rglob("*.h"):
        files["/usr/include/" + p.relative_to(ROOT / "user/include").as_posix()] = (now, p.read_text(encoding="utf-8").encode())
    for p in (ROOT / "user/bin/cc").iterdir():
        files[f"/usr/src/cc/{p.name}"] = (now, p.read_text(encoding="utf-8").encode())
    library = b"!<arch>\n"
    for p in sorted((OUT / "user/lib").glob("*.o")):
        data = p.read_bytes()
        library += f"{p.name + '/':<16}{0:<12}{0:<6}{0:<6}{'644':<8}{len(data):<10}`\n".encode() + data + b"\n" * (len(data) & 1)
    files["/usr/lib/libc.a"] = (now, library)
    for program in (OUT / "bin").iterdir():
        files[f"/bin/{program.name}"] = (now, program.read_bytes())
    for post in posts:
        stamp = calendar.timegm(time.strptime(post["date"], "%Y-%m-%d"))
        files[f"{HOME}/blog/{post['date']}-{post['slug']}.md"] = (stamp, post["text"].encode())
    log = git("log", "--format=%h %ad %s", "--date=short")
    files["/var/log/site.log"] = (now, log.encode())
    # The name for the browser's start page: one byte of coverage per pixel.
    font = ImageFont.truetype(str(ROOT / "tools/font/JetBrainsMono-Bold.ttf"), 160)
    cell = round(font.getlength("s"))
    logo = Image.new("L", (cell * 9, cell * 9 * 5 // 24))
    ImageDraw.Draw(logo).text((0, logo.height), "sub1inear", 255, font, anchor="ls")
    files["/usr/share/img/logo"] = (now, struct.pack("<8H", *logo.size, 1, 0, 8, 256, *logo.size)
                                    + struct.pack("<256I", *(v * 0x10101 for v in range(256))) + logo.tobytes())
    images = [p for p in (ROOT / "blog/images").rglob("*") if p.suffix in (".gif", ".png", ".jpeg", ".jpg")]
    for p in images:
        # Conversion is slow, so results are kept, named after what went in.
        key = hashlib.sha256(p.read_bytes() + p.suffix.encode() + Path(__file__).read_bytes()).hexdigest()
        kept = OUT / "images" / key
        if not kept.exists():
            kept.parent.mkdir(exist_ok=True)
            kept.write_bytes(convert_image(p))
        files[f"/usr/share/img/{p.stem}"] = (now, kept.read_bytes())
    names = re.findall(r"^[TC]\((\w+)", (ROOT / "user/bin/tools/tools.def").read_text(), re.M)
    links = {f"/bin/{name}": "/bin/tools" for name in names}
    dirs = {str(parent).replace("\\", "/") for f in files for parent in Path(f).parents} - {"/"}
    entries = [(d, now, None) for d in dirs] + [(f, t, data) for f, (t, data) in files.items()]
    blob = struct.pack("<I", len(entries) + len(links))
    pad = lambda b: b + b"\0" * (-len(b) % 4)
    for path, stamp, data in sorted(entries, key=lambda e: e[0]):
        name = pad(path.encode() + b"\0")
        blob += struct.pack("<III", stamp, 0xffffffff if data is None else len(data), len(name)) + name
        blob += pad(data or b"")
    for path, target in sorted(links.items()):
        name = pad(path.encode() + b"\0")
        blob += struct.pack("<III", now, 0xfffffffe, len(name)) + name + pad(target.encode() + b"\0")
    (OUT / "rootfs.bin").write_bytes(blob)

# ---- kernel, disk image, site -------------------------------------------------------
def run(*cmd):
    tool = shutil.which(cmd[0]) or sys.exit(f"{cmd[0]} is not installed")
    subprocess.run([tool, *map(str, cmd[1:])], check=True)

def compile_all(sources, folder, *flags):
    """Compiles in parallel and returns the object files."""
    folder.mkdir(parents=True, exist_ok=True)
    objects = [folder / (s.name + ".o") for s in sources]
    with ThreadPoolExecutor() as pool:
        list(pool.map(lambda s, o: run("clang", *CFLAGS, *flags, "-c", s, "-o", o), sources, objects))
    return objects

def build_programs():
    """user/bin/NAME.c or the files in user/bin/NAME/, linked with user/lib, become /bin/NAME."""
    flags = [f"-I{ROOT / 'user/include'}", f"-I{ROOT / 'user/lib'}", f"-I{ROOT / 'kernel'}", "-ffunction-sections", "-fdata-sections"]
    lib = compile_all(sorted((ROOT / "user/lib").glob("*.[cS]")), OUT / "user/lib", *flags)
    programs = {o.name.removesuffix(".c.o"): [o] for o in compile_all(sorted((ROOT / "user/bin").glob("*.c")), OUT / "user/bin", *flags)}
    for folder in filter(Path.is_dir, (ROOT / "user/bin").iterdir()):
        programs[folder.name] = compile_all(sorted(folder.glob("*.c")), OUT / "user/bin" / folder.name, *flags)
    shutil.rmtree(OUT / "bin", ignore_errors=True)
    (OUT / "bin").mkdir()
    link = lambda name, objects: run("ld.lld", "-m", "elf_i386", "--image-base=0x40000000", "-z", "max-page-size=4096", "--gc-sections",
                         "-s", *objects, *lib, "-o", OUT / "bin" / name)
    with ThreadPoolExecutor() as pool:
        list(pool.map(link, programs.keys(), programs.values()))

def build_image():
    objects = compile_all(sorted((ROOT / "kernel").rglob("*.[cS]")), OUT / "kernel",
                          f"-I{ROOT / 'kernel'}", f"-I{OUT}", f"-Wa,-I{OUT}")
    ld = ["ld.lld", "-m", "elf_i386", "-T", ROOT / "kernel/linker.ld", *objects]
    run(*ld, "-o", OUT / "kernel.elf")
    run(*ld, "--oformat=binary", "-o", OUT / "kernel.bin")
    run("clang", "--target=i686-unknown-none-elf", "-c", ROOT / "boot/boot.S", "-o", OUT / "boot.o")
    run("ld.lld", "-m", "elf_i386", "--image-base=0", "-Ttext=0x7c00", "--oformat=binary", "-o", OUT / "boot.bin", OUT / "boot.o")
    boot, kernel = bytearray((OUT / "boot.bin").read_bytes()), (OUT / "kernel.bin").read_bytes()
    assert len(boot) == 8192 and boot[510:512] == b"\x55\xaa"
    sectors = -(-len(kernel) // 512)
    boot[432:436] = struct.pack("<I", sectors)
    image = bytes(boot) + kernel
    track = 63 * 16 * 512  # whole cylinders keep every BIOS happy
    image += b"\0" * (-len(image) % track)
    (OUT / "sub1inear.img").write_bytes(image)
    print(f"kernel {len(kernel) / 1024:.0f} KiB, image {len(image) / 1024:.0f} KiB")

def build_site(posts):
    shutil.rmtree(SITE, ignore_errors=True)
    shutil.copytree(ROOT / "web", SITE)
    (SITE / "sub1inear.img.gz").write_bytes(gzip.compress((OUT / "sub1inear.img").read_bytes(), 9))
    shutil.copytree(ROOT / "blog/images", SITE / "assets/images")  # posts elsewhere link to these
    shutil.copy(ROOT / "tools/font/JetBrainsMono-Regular.ttf", SITE / "vendor")
    shutil.copy(ROOT / "tools/font/OFL.txt", SITE / "vendor/OFL.txt")
    # Browsers cache files separately, so a changed file needs a new address.
    index = SITE / "index.html"
    stamp = lambda m: m[0] + "?v=" + hashlib.sha256((SITE / m[0]).read_bytes()).hexdigest()[:10]
    index.write_text(re.sub(r"vendor/[\w-]+\.\w+|(?:browser|disk)\.js|sub1inear\.img\.gz", stamp, index.read_text(encoding="utf-8")), encoding="utf-8")
    for post in posts:  # old blog addresses open the same post inside the OS
        page = SITE / post["url"]
        page.parent.mkdir(parents=True, exist_ok=True)
        target = f"../../../#{post['slug']}"
        page.write_text(f'<!doctype html><meta charset="utf-8"><title>{post["title"]}</title>'
                        f'<meta http-equiv="refresh" content="0;url={target}"><a href="{target}">{post["title"]}</a>\n',
                        encoding="utf-8")

def main():
    OUT.mkdir(exist_ok=True)
    posts = published_posts()
    build_fonts()
    build_programs()
    build_rootfs(posts)
    build_image()
    build_site(posts)
    if "--serve" in sys.argv:
        # Windows may not know these types, and browsers insist on them.
        http.server.SimpleHTTPRequestHandler.extensions_map.update({".mjs": "text/javascript", ".wasm": "application/wasm"})
        handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=SITE)
        print("http://localhost:8000")
        http.server.ThreadingHTTPServer(("127.0.0.1", 8000), handler).serve_forever()

if __name__ == "__main__":
    main()
