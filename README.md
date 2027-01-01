# thinhv

A thin pass-through hypervisor for finding out why a kernel dies on an Intel PC. It is one UEFI program that sits between the firmware and the boot loader, puts every processor into VT-x guest mode and then starts the boot loader as usual. The system under it keeps the real machine: memory, devices, interrupts and the screen are its own. thinhv only watches, and it still has something to say after the kernel has stopped.

It was written for bringing up [Phorepoc OS](https://github.com/Phorepoc) on machines without a serial port, and works with any kernel that a UEFI boot loader can start.

## What it reports

- A triple fault, a double fault or a reset (port CF9, keyboard controller, ACPI), with the processor, the place, the registers, the stack and the code bytes, held on the screen before the machine really resets.
- Exceptions of the kernel such as `#UD`, `#GP` and `#PF`, before the kernel's own handler sees them.
- Changes of CR0, CR4, EFER and CR3, the start of the other processors, and `HLT` with interrupts off.
- Reads and writes of model specific registers that the processor does not have. They can be answered with 0, so that the kernel goes on.
- Every access to a chosen page or a few registers of a device, with the value.
- A heartbeat of every processor, and a hang: the same place for a number of seconds.
- The text the kernel sends to COM1, also on a machine that has no such port.

The reports go to a strip at the top or bottom of the screen and to the serial port if there is one. The log stays in memory over a warm reset; the next start writes it to the stick as `thinhv-last.txt`.

```
[hv 4.183] cpu0 CR0 10033 -> 80010033 at 2000a3  paging on (long mode)
[hv 4.244] cpu0 RDMSR of MSR 1234 at 200557: the processor has no such register or refuses the value; answered 0
[hv 4.338] cpu0 #UD at 0008:2005b2 error 0 q 0  RSP 20afb8 CR3 201000 interrupts off  code 0f 0b c7 05 42 aa 00 00 02 00 00 00
[hv 4.429] cpu0 watch fee00030 read32 -> 50014  at 200610
```

`python3 sym.py kernel.elf thinhv-last.txt` prints the log with the function names behind the addresses.

## Build

GCC, binutils and Python 3 on 64-bit Linux:

```
bash build.sh        # build/thinhv.efi
```

## Make a USB stick

`stick.sh` needs GRUB's tools, mtools, dosfstools and, for an ISO, xorriso. All of them are in the container image `ghcr.io/phorepoc/arm`.

```
bash stick.sh stick.img system.iso                     # a bootable ISO with /boot/grub/grub.cfg
bash stick.sh stick.img kernel.elf thinhv.cfg "args"   # a multiboot2 kernel and its command line
bash stick.sh stick.img folder/                        # the files of a UEFI stick
```

The image is written to a USB stick as it is. Secure Boot has to be off and VT-x has to be switched on in the firmware's settings. When VT-x is missing or locked, thinhv says so and starts the system without itself; Esc during the first seconds does the same.

## Settings

`thinhv.cfg` in the root of the stick, a text file with one `key=value` on each line. [thinhv.cfg](thinhv.cfg) lists every key with its default. `gpd-win2.cfg` and `gpd-win2-debug.cfg` are examples for a handheld with a portrait panel and no serial port.

## Requirements and limits

- An Intel processor with VT-x, EPT and unrestricted guest mode, started by 64-bit UEFI. AMD processors are not supported.
- The guest sees no VT-x, so a hypervisor cannot run inside it.
- It is a tool for debugging, not a barrier: nothing stops a system that wants to harm the machine.

## Tests

The tests run in [Bochs](https://github.com/bochs-emu/Bochs), which emulates VT-x on any computer. They expect this folder as `/w` and a volume for Bochs as `/b` in the container:

```
docker volume create thinhv-bochs
docker run --rm -v "$PWD":/w -v thinhv-bochs:/b ghcr.io/phorepoc/arm bash /w/test/build-bochs.sh
docker run --rm -v "$PWD":/w -v thinhv-bochs:/b ghcr.io/phorepoc/arm bash /w/test/all.sh
```

`test/all.sh` starts a small kernel that ends in every way thinhv has to recognise; `test/run.sh` starts one kernel or ISO. The logs are in `log/`.

## Licence

AGPL-3.0-only, see [LICENSE](LICENSE). The font is [Spleen](https://github.com/fcambus/spleen) by Frederic Cambus, BSD-2-Clause, see [LICENSES/BSD-2-Clause-spleen.txt](LICENSES/BSD-2-Clause-spleen.txt).
