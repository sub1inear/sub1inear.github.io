# sub1inear OS

My website is a small operating system. It is a 32-bit x86 kernel in C with its own bootloader, and the page boots its disk image in the browser with [v86](https://github.com/copy/v86).

## Build and run

You need Python 3 with Pillow, clang and ld.lld.

```
python tools/build.py --serve      # then open http://localhost:8000
node tools/test.mjs                # boot it headless and test it (Node 22.2+)
qemu-system-i386 -m 128 -drive file=build/sub1inear.img,format=raw
```

## Where things are

```
blog/            posts, published as soon as they are here
  drafts/        posts that are not published
  images/        pictures and videos the posts use
rootfs/          files inside the OS: the About, Projects and Timeline text
boot/            bootloader: disk, memory map, video mode, protected mode
kernel/
  os.h           every shared declaration, grouped by file
  core/          CPU, memory, tasks, filesystem; starts in main.c
  gui/           drawing, windows, widgets
  apps/          boot sequence, terminal, shell, and one file per app
web/             the page around the emulator
  arduboy/       the Ardens emulator and the games it runs
tools/           build script, tests, font
```

To publish a post, put `YYYY-MM-DD-slug.md` in `blog/`. Old post addresses redirect to the same post inside the OS.

`web/arduboy/games/` holds builds of [Rift](https://github.com/sub1inear/rift) (82d6266) and [ArduDemon](https://github.com/sub1inear/ardudemon) (18f3465). To update one, run `pio run` in its repository and copy `.pio/build/arduboy/firmware.hex` over it.

## Third-party files

v86 (BSD-2-Clause), Ardens (MIT), SeaBIOS and its VGA BIOS (LGPL), and JetBrains Mono (OFL). Their licenses sit next to them.
