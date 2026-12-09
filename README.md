# USB MSC Bootloader for STM32MP135

This is a tiny, single-stage USB Mass Storage bootloader for the STM32MP135.
When the board powers on, it can enumerate as a flash drive on your computer, so
you can write SD-card images directly with simple tools like dd--no TF-A, U-Boot,
or complex setup required. Programs can then be loaded and executed immediately,
making it easy to experiment, modify, or add new functionality without
navigating a multi-stage boot chain. It works on the [eval
board](https://www.st.com/en/evaluation-tools/stm32mp135f-dk.html) as well as my
simpler [custom board](https://github.com/js216/stm32mp135_test_board).

Features include:

- Boot Linux: Load kernel and DTB into RAM and execute it
- Write to SD card from USB via Mass Storage Class, like a flash drive
- Load any other program from SD card to DDR and execute it
- Set image or solid color on LCD display; control backlight; read touch (CTP)
- Send Ethernet frame and check on PHY & link status
- Command line with tab completion and "up arrow" history
- Super simple, hackable code: <10k lines of code plus [ST
  HAL](https://wiki.st.com/stm32mpu/wiki/STM32CubeMP13_Package_-_Getting_started)
- Single stage, small (<160 kB), fits into SYSRAM/SRAM
- All features optional and easily removed

### Hardware setup

1. Insert the SD card into the slot.

2. Connect `CN12` (`PWR_IN`), the USB-C port to the right of the screen, to a
   powered USB hub. (Consult this [photo](https://embd.cc/images/board.jpg) for
   connector labels.)

3. Connect `CN10`, the Micro USB left of the screen, to a desktop computer,
   which will enumerate as a serial port (e.g. `/dev/ttyACM0` on Linux, or
   `COM20` on Windows).

4. Connect `CN7`, the USB-C port on the lower left corner of the screen, to a
   host computer. This port will be used to transfer the data via Mass Storage.

### Getting Started

1. To compile the program, install the bare-metal ARM compiler (Debian's
   `gcc-arm-none-eabi`) and run Make:

       make

   This builds for the eval board. For another board, put its `board.h` in a
   directory and name that directory: `make BOARD=path/to/dir`. Run `make
   clean` when switching boards.

   Another compiler is chosen with `CROSS`, its prefix, e.g.
   `CROSS=arm-linux-gnueabihf-`.

   If everything goes well, it should print which binaries were included in the
   generated SD card image:

       File                      LBA      Size       Blocks
       -------------------------------------------------------
       main.stm32                128      124928     244
       blink.bin                 372      12800      25

2. The initial boot can be done with USB-C with DIP switch set to `BOOT = 000`
   (see below for [initial boot
   alternatives](https://github.com/js216/stm32mp135-bootloader#initial-boot-alternatives)):

       STM32_Programmer_CLI.exe -c port=usb1 -w scripts/flash.tsv

3. In the serial console (115200 baud, no parity), the prompt (`> `) should be
   displayed. Write `help` and press Enter to get a list of available commands.

### Using the Bootloader

The bootloader enumerates as a USB flash drive. Use `dd` (on Windows, get
it from [here](http://www.chrysocome.net/dd)) to write the SD card image:

    dd if=build/sdcard.img of=/dev/sdc # on Linux
    dd if=build/sdcard.img of=\\.\E:   # on Windows

WARNING WARNING: This will erase all data on the target device, so double-check that
it is the newly-enumerated SD card and contains no important files.

After writing the SD card, open the serial console (115200 baud) and load the
blink program into DDR using the `two` command, then execute it with `jump`:

    > two
    > jump

This runs the blink program: it just blinks the red led, and prints a message to
UART4. Success! (The `two` commands loads the first partition to 0xC2000000 and
the second to 0xC4000000.)

To run other programs, generate an SD card image containing the bootloader and
the program. For example, the blink SD image was created with:

    make build/sdimage
    build/sdimage build/sdcard.img \
       build/main.stm32 \
       --partition build/blink.bin

`sdimage` prints a table of where each program is installed on the SD card. Use
the shown block number and size with `load_sd` and `jump` to load and run any
program.

### Booting Linux

Running Linux on 32-bit Arm is no different from other "bare-metal" programs:
you load it into memory together with any optional parameters and jump to it.
Do not allow yourself to be misled into thinking it's some kind of a difficult,
mystical process---the kernel will run so long as a few conditions are
satisfied:

- DTB is loaded in memory and register `r2` points to that address
- DDR initialized, MMU and caches disabled, interrupts off, SVC mode
- Allow non-secure access to peripherals used by the kernel (clocks, DDR, etc.)
- Init program provided, e.g. from a simple filesystem

This bootloader takes care of all of these details. Use the bootloader command
`two` to load both the kernel and DTB into RAM, and `jump` to execute it.

An example Linux distribution that works with this bootloader is provided in
[this](https://github.com/js216/stm32mp135_test_board) repository. (Make sure
that the Linux kernel does not do any secure monitor calls, since this
bootloader is nonsecure only: use the provided patches under `test/linux`.) See
[this](https://embd.cc/build-linux-for-stm32mp135-in-under-50-lines-of-makefile)
blog post for a more in-depth explanation on how to put together a complete
Linux system that runs on the STM32MP135 evaluation board.

### Booting Linux from NAND Flash

When `NAND_FLASH` is 1, the bootloader uses the FMC NAND controller
instead of the SD card for storage. The NAND is partitioned as follows:

| Block(s) | Label      | Size   | Description                              |
|----------|------------|--------|------------------------------------------|
| 0-1      | bootloader | 512 KB | Primary and redundant copies             |
| 2-3      | splash     | 512 KB | Boot logo and status-bar font            |
| 4        | ptable     | 256 KB | Partition table (`struct nand_pt`)       |
| 5        | dtb        | 256 KB | Device tree blob                         |
| 6-43     | kernel     | 9.5 MB | Kernel image, skipping bad blocks        |
| 44, 45   | mirrors    | 512 KB | Partition table and DTB copies           |
| 46-141   | rootfs     | 24 MB  | UBI/UBIFS root filesystem                |
| 142-157  | cal        | 4 MB   | Calibration; never written here          |
| 158-255  | nvdata     | 24.5 MB| Settings; never written here             |

`nand_pt.h` holds this layout. It is fixed: the rootfs always starts at
block 46 whatever the kernel's size, so the MTD partitions in the DTB never
change with the kernel. Nothing at or above block 256 (64 MiB) is used.

**Building a NAND image** -- use `nandimage` (`scripts/nandimage.c`):

    make build/nandimage
    build/nandimage nand.img \
        --boot  build/main.stm32 \
        --dtb   linux/arch/arm/boot/dts/board.dtb \
        --kernel linux/arch/arm/boot/zImage \
        --rootfs buildroot/output/images/rootfs.ubi

`nandimage` prints a layout table and embeds a partition table (block 4) that
`fmc_flush` reads to know how many blocks to write.

**Flashing** -- copy `nand.img` to the USB MSC flash drive exposed by the
bootloader, then in the serial console:

    > fmc_flush

USB is blocked during the flush. Ctrl-C cancels after the next 2-second
progress report.

**Booting** -- after flashing, `fmc_bload` loads the kernel and DTB from their
NAND partitions into DDR, then `jump` executes the kernel:

    > fmc_bload
    > jump

Autoboot does both steps automatically after the key-press timeout.

**Stopping autoboot without a terminal** -- a jumper from the console
header's RX pin to its GND pin holds the console RX line low. If RX stays low
for 20 ms at power-on, the bootloader skips autoboot, prints `Boot stopped:
console RX held low` on the console and the splash, and waits at the prompt
with USB up. A serial adapter that holds a break during power-up does the
same. The console cannot receive while RX is held low, so remove the jumper
to type commands.

**Rootfs geometry** -- build the UBI image with these parameters (matching the
MX30LF4G28AD chip):

    PEB size  = 262144  (256 KB)
    LEB size  = 253952  (256 KB - 2 x 4 KB OOB pages)
    min I/O   = 4096
    sub-page  = 4096

In Buildroot:

    BR2_TARGET_ROOTFS_UBI=y
    BR2_TARGET_ROOTFS_UBI_PEBSIZE=0x40000
    BR2_TARGET_ROOTFS_UBIFS_LEBSIZE=0x3e000
    BR2_TARGET_ROOTFS_UBIFS_MINIOSIZE=0x1000
    BR2_TARGET_ROOTFS_UBI_SUBSIZE=4096
    BR2_TARGET_ROOTFS_UBIFS_MAXLEBCNT=180

### Configuration Flags

Each board has its own `board.h` with its pins, DDR settings, USB IDs and
feature flags. The [STM32MP135F eval
board](https://www.st.com/en/evaluation-tools/stm32mp135f-dk.html)'s is
[`boards/dk/board.h`](boards/dk/board.h); copy it as the start for a new board,
which can live outside this repository (see `BOARD` above) together with any
`.c` files the board needs.

Application specific functionality is selected per board: every flag below is
`#define`d to `1` or `0` in the board's `board.h`, which is the
single source of truth. Flags are always defined, so guards are written `#if
FLAG` rather than `#ifdef FLAG` -- an `#ifdef` would be true even for a disabled
flag. Any file that tests a flag must include `board.h`. Because `board.h` is
included after the command line is applied, passing `-DFLAG` does not enable a
flag that `board.h` sets to `0`; edit the board's file instead.

- `AUTOBOOT_SECONDS` sets how `main()` reaches the kernel: negative goes
  straight to the interactive prompt and stays there, 0 loads from the boot
  medium and jumps to it at once, and a positive value first offers that many
  seconds in which any key stops the autoboot
- `ETHERNET` brings up Ethernet and defines the `eth_*` and `send_frame`
  commands
- `LCD_DISPLAY` enables the LCD and the splash; when 0, `lcd_init()` is a
  no-op
- `CTP_ENABLED` enables the CTP touch controller, which also stops autoboot
- `NAND_FLASH` changes the USB MSC and bootloading code to use NAND flash (SD
  card is used by default when `NAND_FLASH` is 0)
- `LMK5B12204_ENABLED` enables the SPI driver for the LMK5B12204 clock
  generator that feeds `OSC_IN`; the board then provides `lmk_board_load()`
  (see `lmk.h`) with its register set. When 0, HSE runs off a crystal and
  the `lmk_*` commands are omitted
- `USE_MCP23x17` is 1 on boards that reach the Ethernet PHY reset through
  an MCP23x17 I/O expander, and 0 where the PHY is wired directly
- `USB_VBUS_SENSING` is 1 where VBUS reaches the USB OTG VBUS pin
- `DIAG_TESTS` defines the `diag` and `align_test` commands
- `NAND_TESTS` defines the `fmc_test_*`, `fmc_inject_pgm_fail` and
  `fmc_corrupt_*` commands
- `MEM_ACCESS` defines the `peek`, `poke` and `print_ddr` commands
- `BRINGUP_CMDS` defines the `hse_switch`, `lse_init`, `backlight`, `color`
  and `two` commands

`BOARD_NAME` is printed by `help`, and `BOARD_COMMANDS` lists the board's own
entries for the command table (empty for most boards); any `.c` files in the
board's directory are compiled in. `BOARD_USB_VID`, `BOARD_USB_PID`,
`BOARD_USB_MANUFACTURER` and `BOARD_USB_PRODUCT` fill the USB device
descriptor, and `BOARD_SCSI_VENDOR` (8 characters) and `BOARD_SCSI_PRODUCT`
(16 characters) the SCSI inquiry data.

`main()` calls every module's init in sequence, unconditionally. A module that
is switched off compiles its init to a no-op stub, so disabling a feature is
always a `board.h` edit and never an edit to `main()`.

Note that if too much functionality is enabled at once, it may not all fit into
SRAM anymore!

### Initial Boot Alternatives

The initial download as explained above requires the
[STM32CubeProgrammer](https://www.st.com/en/development-tools/stm32cubeprog.html),
which implements the custom DFU (Device Firmware Upgrade) protocol used by ST.
There are other ways to load this program onto the STM32MP135 that do not
require the STM32CubeProgrammer:

- Use a separate computer to copy the image (`build/sdcard.img`) directly to the
  beginning of the SD card, re-insert the card into the board, set `BOOT = 101`
  (SD card boot), and press the reset button.

- Alternatively: Use the UART bootloader (`BOOT = 000`, "serial boot") to
  write the bootloader directly into SYSRAM:

      make install PORT=/dev/ttyUSB0

- Or even: Use JTAG (`BOOT = 100`, "engineering boot"):

      JLinkGDBServer.exe -device STM32MP135F -if swd -port 2330
      arm-none-eabi-gdb.exe -q -x scripts/load.gdb

### References

- [Build Linux for STM32MP135 in under 50 Lines of Makefile](https://embd.cc/build-linux-for-stm32mp135-in-under-50-lines-of-makefile)
- [SD card on bare-metal STM32MP135](https://embd.cc/sdcard-on-bare-metal-stm32mp135)
- [Unsecuring STM32MP135 TrustZone](https://embd.cc/unsecuring-stm32mp135-trustzone)
- [Linux Bring-Up on a Custom STM32MP135 Board](https://embd.cc/linux-bringup-on-custom-stm32mp135-board)
- [USB Bring-Up on a Custom STM32MP135 Board](https://embd.cc/usb-bringup-on-custom-stm32mp135-board)
- [STM32MP135 Flashing via USB with STM32CubeProg](https://embd.cc/stm32mp135-linux-cubeprog)
- [Boot STM32MP135 Over UART With Python](https://embd.cc/boot-stm32mp135-over-uart-with-python)

### Contributing

Questions, bug reports, and bring-up notes are welcome--feel free to open a
GitHub issue if something isn't clear or if you run into hardware issues on your
own STM32MP135 board. Even simple questions help improve the documentation.

Small, focused pull requests are also appreciated. Please follow the general
style of the existing code and keep features optional so the bootloader stays
small and easy to understand. Run static code analysis via `make check` before
committing changes.

### Author

Jakob Kastelic (Stanford Research Systems)
