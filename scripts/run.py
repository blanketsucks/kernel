from typing import NamedTuple

from enum import Enum
import argparse
import pathlib
import subprocess
import sys

CWD = pathlib.Path(__file__).parent
ROOT = CWD.parent

DEFAULT_DISK_IMAGE = CWD / 'disk.img'

DEFAULT_KERNEL_LOCATION = ROOT  / 'build' / 'kernel' / 'kernel.bin'
DEFAULT_LOADER_LOCATION = ROOT / 'build' / 'kernel' / 'loader' / 'loader.bin'

DEFAULT_QEMU_ARGS: list[str] = ['-D', 'qemu.log', '-d', 'cpu_reset,int,guest_errors,unimp', '-no-reboot', '-no-shutdown']

class USBController(str, Enum):
    OHCI = 'ohci'
    UHCI = 'uhci'
    EHCI = 'ehci'
    xHCI = 'xhci'

class DiskImage(NamedTuple):
    file: str
    format: str = 'raw'
    interface: str = 'ide'
    id: str = 'disk'

    def build(self) -> str:
        return f'file={self.file},format={self.format},if={self.interface},id={self.id}'

class QemuArgs(NamedTuple):
    kernel: str
    disk_image: DiskImage

    memory: int

    debug: bool
    serial: bool
    monitor: bool
    uefi: bool
    usb: bool
    usb_controller: USBController
    use_loader: bool
    virtio_gpu: bool
    kvm: bool
    no_hpet: bool

    ovmf: str

    cpus: int

    cmdline: list[str] = []

    netdev: str = 'user,id=net0,hostfwd=tcp:127.0.0.1:8888-10.0.2.15:8888'
    devices: list[str] = ['ac97,audiodev=snd0', 'e1000,netdev=net0']

    def build_disk_image_argument(self) -> list[str]:
        return ['-drive', self.disk_image.build()]

    def build_memory_argument(self) -> list[str]:
        return ['-m', str(self.memory)]

    def build_serial_argument(self) -> list[str]:
        if self.monitor:
            return ['-monitor', 'stdio']

        return ['-serial', 'stdio'] if self.serial else []

    def build_debug_argument(self) -> list[str]:
        return ['-s', '-S'] if self.debug else []

    def build_network_argument(self) -> list[str]:
        return ['-netdev', self.netdev]

    def build(self) -> list[str]:
        args = [
            *DEFAULT_QEMU_ARGS,
            *self.build_disk_image_argument(),
            *self.build_memory_argument(),
            *self.build_serial_argument(),
            *self.build_debug_argument(),
            *self.build_network_argument()
        ]

        args.extend(['-audiodev', 'pa,id=snd0'])
        if self.usb:
            if self.usb_controller is USBController.UHCI:
                args.append('-usb')
            elif self.usb_controller is USBController.OHCI:
                args.extend(['-device', 'pci-ohci,id=usb-bus'])
            else:
                # TODO: Support
                ...

            args.extend(['-device', 'usb-audio,bus=usb-bus.0,audiodev=snd0'])

        if self.virtio_gpu:
            args.extend(['-device', 'virtio-gpu-pci'])

        for device in self.devices:
            args.extend(['-device', device])
        if self.use_loader and not self.uefi:
            args.extend(['-kernel', str(DEFAULT_LOADER_LOCATION), '-initrd', self.kernel])
            self.cmdline.append('root=/dev/hda2')

        if self.uefi:
            args.extend(['-bios', self.ovmf])
            args.extend(['-machine', 'q35'])

        if self.kvm:
            if sys.platform == 'win32':
                args.extend(['-accel', 'whpx', '-cpu', 'qemu64,+invtsc'])
            else:
                args.extend(['-accel', 'kvm', '-cpu', 'host,+invtsc'])
        else:
            args.extend(['-cpu', 'max'])

        if not self.uefi:
            args.extend(['-append', ' '.join(self.cmdline)])

        if self.no_hpet:
            args.extend(['-machine', 'hpet=off'])

        args.extend(['-smp', str(self.cpus)])
        return args

def main():
    parser = argparse.ArgumentParser(description='Run kernel in QEMU.')

    parser.add_argument('--kernel', type=str, default=DEFAULT_KERNEL_LOCATION, help='Path to kernel image.')

    parser.add_argument('--qemu', type=str, default=None, help='Path to QEMU executable.')
    parser.add_argument('--disk-image', type=str, default=DEFAULT_DISK_IMAGE, help='Path to disk image.')
    parser.add_argument('--memory', type=int, default=256, help='Amount of memory to allocate to QEMU (in MB).')
    parser.add_argument('--debug', action='store_true', help='Run QEMU in debug mode and listen to GDB connections.')
    parser.add_argument('--with-monitor', action='store_true', help='Run QEMU with a monitor (useful for debugging).')
    parser.add_argument('--disable-loader', action='store_true', help='Run the kernel without the 64-bit loader.')
    parser.add_argument('--usb', action='store_true', help='Enable USB support.')
    parser.add_argument('--usb-controller', type=USBController, default='uhci', help='USB controller type (default: uhci).')
    parser.add_argument('--enable-virtio-gpu', action='store_true', help='Enable VirtIO GPU support.')
    parser.add_argument('--init', type=str, default='/bin/shell', help='Path to the initial process to run.')
    parser.add_argument('--uefi', action='store_true', help='Run kernel in UEFI mode.')
    parser.add_argument('--kvm', action='store_true', help='Enable KVM.')
    parser.add_argument('--cpus', type=int, default=1, help='Number of CPUs.')
    parser.add_argument('--cmdline', type=str, default=None, help='Command line to pass the kernel')
    parser.add_argument('--no-hpet', action='store_true', help='Disable emulation of the HPET.')

    action = parser.add_argument('--ovmf', type=str, default=None, help='Path to OVMF firmware')

    if sys.platform == 'linux':
        action.default = '/usr/share/ovmf/OVMF.fd'
    elif sys.platform == 'darwin':
        action.default = '/usr/local/share/qemu/OVMF.fd'
    elif sys.platform == 'win32':
        action.default = 'C:/Program Files/qemu/OVMF.fd'

    args = parser.parse_args()

    cmdline = args.cmdline.split(',') if args.cmdline else []
    qemu_args = QemuArgs(
        disk_image=DiskImage(args.disk_image),
        kernel=str(args.kernel),
        memory=args.memory,
        debug=args.debug,
        monitor=args.with_monitor,
        uefi=args.uefi,
        ovmf=args.ovmf,
        kvm=args.kvm,
        serial=True,
        usb=args.usb,
        no_hpet=args.no_hpet,
        usb_controller=args.usb_controller,
        use_loader=not args.disable_loader,
        virtio_gpu=args.enable_virtio_gpu,
        cpus=args.cpus,
        cmdline=cmdline
    )

    qemu_args.cmdline.append(f'init={args.init}')

    if not args.qemu:
        args.qemu = 'qemu-system-x86_64'

    command = [args.qemu, *qemu_args.build()]
    print(' '.join(command), end='\n\n')

    try:
        subprocess.run(command)
    except KeyboardInterrupt:
        pass

if __name__ == '__main__':
    main()
