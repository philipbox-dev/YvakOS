<div align="center">
  <img src="images/logo.png" alt="YvakOS" width="140">

  <h1>YvakOS</h1>

  An x86-64 operating system written from scratch in C++ and assembly.<br>
  Version 2.1.1 "Brusok". Made by philipbox, Yvak Inc.
</div>

[Русский](README.md) | [Illustrated handbook](docs/2.0.en.md) | [News](docs/news.en.md)

![The Aurora desktop](screenshots/2.0/aurora.jpg)

YvakOS boots from a USB drive on an ordinary PC and goes straight to a desktop. There is no Linux or Windows inside: the kernel, drivers, window system, file systems, networking with HTTPS, browser, Telegram client, C compiler and language model runner are part of the project. I borrowed code only where writing my own made no sense: BearSSL for encryption, QuickJS-ng for JavaScript, decoders for H.264, AAC and Opus. The full list is in [CREDITS.md](CREDITS.md).

| | |
|---|---|
| ![Zen](screenshots/2.0/zen.jpg) | ![Winter](screenshots/2.0/zima.jpg) |
| ![Files](screenshots/2.0/fajly.jpg) | ![Terminal](screenshots/2.0/terminal.jpg) |

## Try it

Start with the full image and press F2 in the boot menu for English. In QEMU:

```sh
qemu-system-x86_64 -machine q35 -m 4096 -smp 4 -enable-kvm -cpu host -cdrom yvakos-2.1.1.iso
```

Without a disk, changes disappear at shutdown. The [handbook](docs/2.0.en.md) covers USB drives, all the desktops, keyboard shortcuts and what to do when something breaks.

## Build it

On Arch or Manjaro:

```sh
sudo pacman -S --needed clang lld limine mtools libisoburn nasm qemu-base edk2-ovmf make python chromium python-pillow
make iso     # build/yvakos.iso
make run     # start it in QEMU
make test    # tests that run on Linux
```

The desktop and apps are in English and Russian. Terminal help, the built-in manual and most technical chapters in `docs/` are in Russian.
