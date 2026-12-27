# sub1inear OS
**The machine you are using.**

A 32-bit x86 kernel in C with its own bootloader, scheduler, filesystem, window system and shell. No libraries and no other operating system underneath.

- **Boot:** a two-stage loader reads the kernel from disk, sets a video mode and enters protected mode.
- **Programs:** each runs in ring 3 with its own memory, and is preempted by the timer. A broken one is stopped, and nothing else notices.
- **Shell:** `sh` has pipes, job control, functions, arithmetic and `$(...)`, and completes and highlights as you type. More than 80 other programs are in `/bin`.
- **C compiler:** `cc` turns ANSI C into programs, right here. It has its own preprocessor, code generator and linker, and compiles itself from `/usr/src/cc`. Try `cc -run life.c`, or Run in the editor.
- **Files:** what you change in your home directory is saved to a second disk, which your browser keeps. A save is complete or it never happened.
- **Desktop:** every icon is a file in `~/Desktop`. Move, rename or delete them, there or with `mv` and `rm`.
- **Graphics:** software rendering with antialiased text. Only changed parts of the screen are redrawn.
- **Browser:** tabs, bookmarks and a search engine. Search results and Wikipedia are drawn by this OS. Other sites load live in the window, if they allow it.
- **Network:** a driver for NE2000 cards and a TCP/IP stack, with `ping`, `dns`, `wget`, `nc` and `httpd`. On the web, this page is the router: it can only fetch what sites let other web pages read, and it answers pings itself. In QEMU there is no such limit.
- **Sound:** a Sound Blaster 16 driver that mixes whatever programs write to `/dev/audio`. `play` performs WAV files and tunes written as text; see `~/Music`.
- **Arduboy games:** Rift and ArduDemon run in the Ardens emulator. The page places it inside a window that this OS controls.
- **In the browser:** v86 emulates the PC. The same disk image boots in QEMU.

Your files stay in this browser. `reset --desktop` tidies up and keeps them; `reset --all` removes them.

!app term|Open a terminal
!app monitor|Watch it run
