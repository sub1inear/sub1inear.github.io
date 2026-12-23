# sub1inear OS
**The machine you are using.**

A 32-bit x86 kernel in C with its own bootloader, scheduler, filesystem, window system and shell. No libraries and no other operating system underneath.

- **Boot:** a two-stage loader reads the kernel from disk, sets a video mode and enters protected mode.
- **Tasks:** cooperative multitasking, each task with its own stack. The CPU halts when nothing needs it.
- **Files:** an in-memory tree with sorted directories, so each name is found by binary search. Try **stat** on a file to count the comparisons.
- **Graphics:** software rendering with antialiased text. Only changed parts of the screen are redrawn.
- **Arduboy games:** Rift and ArduDemon run in the Ardens emulator. The page places it inside a window that this OS controls.
- **In the browser:** v86 emulates the PC. The same disk image boots in QEMU.

Changes to files last until you reboot.

!app term|Open a terminal
!app monitor|Watch it run
