# USB MSC Bootloader for STM32MP135

This is a single-stage bootloader for the STM32MP135. It runs from the
internal SRAM, brings up the clocks and DDR, and offers a serial command line.
Over USB it shows up as a flash drive that holds the SD card (or, on NAND
boards, a DDR buffer for the NAND image), so an image is written with `dd`.
It then loads Linux or any other program into DDR and jumps to it. It needs no
TF-A or U-Boot. It runs on the
[STM32MP135F-DK](https://www.st.com/en/evaluation-tools/stm32mp135f-dk.html)
and on boards described by a `board.h` of their own, such as this [custom
board](https://github.com/js216/stm32mp135_test_board).

### Quick start on the STM32MP135F-DK

1. Install the tools (Debian names):

       sudo apt install make gcc gcc-arm-none-eabi picocom

2. Build:

       make

   This builds `build/main.stm32` (the bootloader) and `build/sdcard.img`, an
   SD card image that holds the bootloader and, as the first partition, a test
   program (`build/blink.bin`). It prints where each file lies on the card:

       File                      LBA      Size       Blocks
       -------------------------------------------------------
       main.stm32                128      109056     213
       blink.bin                 341      12800      25

3. Connect the board ([photo](https://embd.cc/images/board.jpg)): put an SD
   card in the slot, connect `CN12` (`PWR_IN`, the USB-C port right of the
   screen) to a powered hub, connect `CN10` (the ST-LINK Micro USB port left
   of the screen) to the computer for the console. Leave `CN7` (the USB-C
   port at the lower left corner of the screen) unplugged for now: in serial
   boot the ROM answers on USB as soon as a computer enumerates it, and then
   no longer on the UART.

4. Set the boot switches to `BOOT = 000` (serial boot), press reset, and load
   the bootloader into SRAM through the boot ROM over the console UART (on
   the DK, the ST-LINK's serial port):

       PORT=$(ls /dev/serial/by-id/usb-STMicroelectronics_STLINK-V3_*-if01)
       make install PORT=$PORT

   Then connect `CN7` to the computer for the USB drive.

5. Open the console:

       make term PORT=$PORT

   The bootloader prints the chip's UID and the reset cause, then waits 3
   seconds before it boots from the SD card. A key on the console or a touch
   on the panel within those 3 seconds stops it at the `> ` prompt. A card
   without an MBR or without a first partition leaves it at the prompt as
   well. Type `help` to list the commands.

6. At the prompt the SD card appears on the computer as a USB drive. Find it
   with `lsblk` and write the image to the whole device (this erases the
   card):

       sudo dd if=build/sdcard.img of=/dev/sdX bs=1M conv=fsync

7. Set `BOOT = 101` (SD card boot) and press reset. The ROM now starts the
   bootloader from the card, and after 3 seconds the bootloader loads the
   first partition and jumps to it: the blink program blinks the red LED and
   prints `Blinking: ` on the console.

### What the DK build does

`boards/dk/board.h` turns on:

- loading from the SD card, and the USB drive that exposes the card
- the LCD (black at start) and the touch panel, whose touch stops autoboot
- the STPMIC1 power management IC
- the `diag`, `align_test`, `peek`, `poke`, `print_ddr`, `two`,
  `backlight`, `color`, `hse_switch` and `lse_init` commands

It leaves off Ethernet (`eth_*` and `send_frame`), NAND flash, the boot splash
(which needs both `LCD_DISPLAY` and `NAND_FLASH`) and the LMK5B12204 clock
generator. The DK build uses about 114 KiB of the 160 KiB of SYSRAM and SRAM.

### Building

`make` with no target builds `build/sdcard.img`. Other targets:

- `make build/main.stm32` builds only the bootloader.
- `make install PORT=...` loads `build/main.stm32` through the boot ROM's
  UART protocol (`BOOT = 000`) with `build/uart_boot`, a C program in
  `scripts/uart_boot.c`. It sets the port to the ROM's 115200 baud, 8E1, so
  any serial adapter on the console UART works.
- `make term PORT=...` opens the console (115200 baud, 8N1) with `picocom`.
- `make destroy DRIVE=/dev/sdX` writes `build/sdcard.img` over the start of
  `DRIVE` with `dd`, which destroys what the drive held there.
- `make clean` removes `build/`. Run it when switching boards.
- `make check` runs the static checks (see Contributing).

Variables:

- `BOARD=dir` builds for the board whose `board.h` (and any `.c` files) is in
  `dir`; the default is `boards/dk`.
- `CROSS` is the cross compiler's prefix; the default is `arm-none-eabi-`.
- `HOSTCC` compiles the host tools in `scripts/`; the default is `cc`.
- `CFLAGS_EXTRA` adds flags to every target compile.

`make check` also needs `clang-format`, `cppcheck`, `clang-tidy` (with
`run-clang-tidy`), `bear`, `python3` and `graphviz`.

### Loading programs from the SD card

`build/sdimage` builds a card image from the bootloader and programs:

    make build/sdimage
    build/sdimage build/sdcard.img build/main.stm32 --partition build/blink.bin

It writes the files before `--partition` from LBA 128, where the ROM finds the
bootloader, and puts each file after `--partition` in an MBR partition. It
prints the LBA and size of each.

- `two` loads the first partition to 0xC2000000 and, if there is one, the
  second (the DTB) to 0xC4000000. It refuses a partition that does not fit
  below the next one or that runs past the end of the card.
- `load_sd [length_blocks [sd_block [dest_addr]]]` loads `length_blocks`
  blocks from `sd_block` to `dest_addr`. The defaults are 15000 blocks, block
  896 and 0xC2000000. For the blink program above:

      > load_sd 25 341
      > jump

- `jump [target_addr]` jumps to `target_addr` (default 0xC2000000). Unless
  the last load succeeded, it prints `jump: no kernel loaded` and stays at
  the prompt.
- `mbr_load` prints the card's partition table.

Autoboot loads the partitions as `two` does and then jumps. When the load
fails, the bootloader stays at the prompt and starts the USB drive.

### Autoboot and the reset cause

`AUTOBOOT_SECONDS` in `board.h` sets what happens at start: a negative value
goes straight to the prompt, 0 boots at once, and a positive value waits that
many seconds for a key or a touch. Unless `AUTOBOOT_SECONDS` is negative, the
bootloader also skips autoboot when the console's receive line, UART4 RX
(PD8), is low for the first 20 ms, held there by a wire to ground or by a
serial adapter that sends a break. It then prints `Boot stopped: console RX
held low`. The console cannot receive while the line stays low.

The bootloader prints the reset cause at start (for example `reset POR
(0x...)`). Before the jump it appends `reset_cause=NAME,0xFLAGS` to
`bootargs` in the DTB's `/chosen` node. The DTB must already have a
`bootargs` property; without one the bootloader prints `dtb: no bootargs in
/chosen` and jumps anyway.

### Booting Linux

The kernel runs once the DTB is in memory with `r2` pointing to it, DDR is up,
the MMU and caches are off, interrupts are off, the CPU is in SVC mode, the
peripherals the kernel uses allow non-secure access, and there is an init
program. The bootloader does all of this. Put the kernel (`zImage`) in the
first partition and the DTB in the second; `two` and `jump`, or autoboot, then
start it.

An example Linux system for this bootloader is in
[this](https://github.com/js216/stm32mp135_test_board) repository. The
bootloader runs only in the non-secure world, so the kernel must not make
secure monitor calls: use the patches under `test/linux`. See
[this](https://embd.cc/build-linux-for-stm32mp135-in-under-50-lines-of-makefile)
post for how to build a complete Linux system for the DK.

### Other ways to load the bootloader

- Over USB DFU (`BOOT = 000`, the `CN7` port) with [STM32CubeProgrammer](
  https://www.st.com/en/development-tools/stm32cubeprog.html):

      STM32_Programmer_CLI -c port=usb1 -w scripts/flash.tsv

- Write `build/sdcard.img` to the card on a computer
  (`sudo dd if=build/sdcard.img of=/dev/sdX bs=1M conv=fsync`), put the card
  in the board, set `BOOT = 101` and press reset.

- Use a J-Link with `BOOT = 100` (engineering boot):

      JLinkGDBServerCLExe -device STM32MP135F -if swd -port 2330
      gdb-multiarch -q -x scripts/connect.gdb

  `scripts/connect.gdb` loads `build/main.elf` and stops at `main` and at the
  handoff to the next program. `scripts/load.gdb` is for debugging the Linux
  kernel: it loads and starts the bootloader, and reads symbols from
  `build/vmlinux` and sources from `linux/`, neither of which is in this
  repository.

### Custom boards

Each board has a `board.h` with its pins, DDR settings, USB IDs and feature
flags. Copy [`boards/dk/board.h`](boards/dk/board.h) to a directory of its own,
which can be outside this repository, and build with `make BOARD=dir`. Any
`.c` files in that directory are compiled in.

Every flag is `#define`d to 1 or 0 in `board.h`, so code tests it with `#if
FLAG`, never `#ifdef FLAG`. A file that tests a flag must include `board.h`.
`board.h` overrides the command line, so change a flag there, not with
`-DFLAG`.

- `AUTOBOOT_SECONDS`: see Autoboot above
- `ETHERNET` brings up Ethernet and adds the `eth_*` and `send_frame`
  commands
- `LCD_DISPLAY` enables the LCD, and with `NAND_FLASH` the splash
- `CTP_ENABLED` enables the touch controller, whose touch stops autoboot
- `NAND_FLASH` stores and boots from NAND flash instead of the SD card
- `LMK5B12204_ENABLED` adds the SPI driver and `lmk_*` commands for an
  LMK5B12204 clock generator that feeds `OSC_IN`; the board then provides
  `lmk_board_load()` (see `lmk.h`) with its register set
- `STPMIC1_ENABLED` sets up an STPMIC1 power management IC at start
- `USE_MCP23x17` is 1 where the Ethernet PHY reset goes through an MCP23x17
  I/O expander, and 0 where the PHY reset is wired directly
- `USB_VBUS_SENSING` is 1 where VBUS reaches the USB OTG VBUS pin
- `DIAG_TESTS` adds the `diag` and `align_test` commands
- `NAND_TESTS` adds the `fmc_test_*`, `fmc_inject_pgm_fail` and
  `fmc_corrupt_*` commands
- `MEM_ACCESS` adds the `peek`, `poke` and `print_ddr` commands
- `BRINGUP_CMDS` adds the `hse_switch` and `lse_init` commands, `two` on SD
  boards, and `backlight` and `color` on LCD boards

`BOARD_HSE_MODE` is the HSE mode passed to the HAL: `RCC_HSE_ON` for a
crystal, `RCC_HSE_BYPASS_DIG` for a digital clock on `OSC_IN`. `help` prints
`BOARD_NAME`, and `BOARD_COMMANDS` adds the board's own entries to the command
table. `BOARD_USB_VID`, `BOARD_USB_PID`, `BOARD_USB_MANUFACTURER` and
`BOARD_USB_PRODUCT` fill the USB device descriptor, and `BOARD_SCSI_VENDOR`
(8 characters) and `BOARD_SCSI_PRODUCT` (16 characters) the SCSI inquiry data.

`main()` calls each module's init. A module that is switched off compiles its
init to an empty stub, except the touch controller: `main()` calls
`ctp_init()` only when `CTP_ENABLED` is 1. If too much is enabled, the
bootloader no longer fits in SRAM.

#### NAND flash

With `NAND_FLASH` at 1 the bootloader keeps everything on a NAND with 4 KiB
pages and 256 KiB blocks, and the ROM boots it with `BOOT = 011`. The layout
is fixed in `src/nand_pt.h`:

| Block(s) | Label      | Size     | Contents                                |
|----------|------------|----------|-----------------------------------------|
| 0-1      | bootloader | 512 KiB  | Primary and redundant copies            |
| 2-3      | splash     | 512 KiB  | Boot logo and status line font          |
| 4        | ptable     | 256 KiB  | Partition table (`struct nand_pt`)      |
| 5        | dtb        | 256 KiB  | Device tree blob                        |
| 6-43     | kernel     | 9.5 MiB  | Kernel image, skipping bad blocks       |
| 44, 45   | mirrors    | 512 KiB  | Partition table and DTB copies          |
| 46-141   | rootfs     | 24 MiB   | UBI root filesystem                     |
| 142-157  | cal        | 4 MiB    | Calibration; fmc_flush never writes it  |
| 158-255  | nvdata     | 24.5 MiB | Settings; fmc_flush never writes it     |

The rootfs always starts at block 46, so the MTD partitions in the DTB do not
change with the kernel's size. Nothing at or above block 256 is used.

Build the NAND image with `nandimage`:

    make build/nandimage
    build/nandimage nand.img \
        --boot   build/main.stm32 \
        --splash splash.bin \
        --dtb    board.dtb \
        --kernel zImage \
        --rootfs rootfs.ubi

It prints the layout and writes the partition table, with the kernel's SHA-256
digest, into block 4. Write `nand.img` raw to the USB drive, which on NAND
boards is a 256 MiB buffer in DDR, then flush it to the NAND from the console:

    sudo dd if=nand.img of=/dev/sdX bs=1M conv=fsync
    > fmc_flush

`fmc_flush` writes the blocks the image's partition table names; `fmc_flush n`
writes the first `n` blocks instead (2 for the bootloader alone). It never
writes at or above block 142, the first calibration block. USB is blocked
while it runs, and Ctrl-C stops it at the next progress report, which comes
every 2 seconds.

`fmc_bload` loads the DTB and the kernel into DDR, and `jump` starts the
kernel; autoboot does both. When `BLOAD_KERNEL_HASH_CHECK` in `src/nand_pt.h`
is 1, `fmc_bload` checks the kernel against the digest in the partition table.
On a mismatch it prints `kernel: hash mismatch` and `bload: refused`, and
`jump` refuses.

The other NAND commands: `fmc_erase [n]` erases from block 0 (by default every
block below the calibration blocks), `fmc_erase_range first end` erases blocks
`first` to `end-1`, calibration included, `fmc_scan` rebuilds the bad block
table, `fmc_load [n]` reads the NAND back into the DDR buffer, and
`relocate_initrd` copies 32 MiB from the DDR buffer to the recovery initrd
address, 0xD8000000.

For the rootfs, build UBI with these parameters (Buildroot names):

    BR2_TARGET_ROOTFS_UBI=y
    BR2_TARGET_ROOTFS_UBI_PEBSIZE=0x40000
    BR2_TARGET_ROOTFS_UBIFS_LEBSIZE=0x3e000
    BR2_TARGET_ROOTFS_UBIFS_MINIOSIZE=0x1000
    BR2_TARGET_ROOTFS_UBI_SUBSIZE=4096
    BR2_TARGET_ROOTFS_UBIFS_MAXLEBCNT=92

A LEB is a 256 KiB block less two 4 KiB pages of UBI headers, and the 96
blocks of the rootfs partition hold at most 92 LEBs, since UBI keeps 4 blocks
for itself.

#### Splash

With `LCD_DISPLAY` and `NAND_FLASH` both at 1, the bootloader shows a logo and
a status line from the splash blocks while it starts. `scripts/mksplash.py`
builds the blob, which starts with `BLSPLASH`, from an SVG logo (`--logo`) or
an LVGL RGB565 image (`--lvgl`) and a TrueType font:

    python3 scripts/mksplash.py splash.bin --logo logo.svg --font font.ttf \
        --panel 800x480

It needs `python3` and Pillow, and ImageMagick (`magick`) for an SVG logo.
`--width` sets the logo's width, `--font-px` the font size, and `--fg` and
`--bg` the colours as hex RGB. `nandimage --splash` puts the blob in blocks
2-3.

### References

- [Build Linux for STM32MP135 in under 50 Lines of Makefile](https://embd.cc/build-linux-for-stm32mp135-in-under-50-lines-of-makefile)
- [SD card on bare-metal STM32MP135](https://embd.cc/sdcard-on-bare-metal-stm32mp135)
- [Unsecuring STM32MP135 TrustZone](https://embd.cc/unsecuring-stm32mp135-trustzone)
- [Linux Bring-Up on a Custom STM32MP135 Board](https://embd.cc/linux-bringup-on-custom-stm32mp135-board)
- [USB Bring-Up on a Custom STM32MP135 Board](https://embd.cc/usb-bringup-on-custom-stm32mp135-board)
- [STM32MP135 Flashing via USB with STM32CubeProg](https://embd.cc/stm32mp135-linux-cubeprog)
- [Boot STM32MP135 Over UART With Python](https://embd.cc/boot-stm32mp135-over-uart-with-python);
  `scripts/uart_boot.c` speaks the same protocol in C.

### Contributing

Questions, bug reports and bring-up notes are welcome as GitHub issues. Small,
focused pull requests are welcome too: follow the style of the existing code
and keep features optional. Run `make check` before committing.

### Author

Jakob Kastelic (Stanford Research Systems)

### License

The bootloader is under the MIT license (`LICENSE`), copyright Stanford
Research Systems, Inc. Other code keeps its own license, as its SPDX line
says, with the full texts in `LICENSES/`:

- ST's HAL, LL and board drivers in `drivers/`: BSD-3-Clause.
- ARM's CMSIS files and ST's CMSIS device files in `drivers/`, and
  `test/startup.c`: Apache-2.0.
- `utils/printf.c`: MIT.
- `.clang-format`, the Linux kernel's, and the kernel patches in
  `test/linux/patches/`: GPL-2.0, as the kernel is.
