# NSO GameCube Controller for Linux

`nso-gc` turns up to four wired Nintendo Switch Online GameCube controllers
(USB ID `057e:2073`) into Linux gamepads. It supports calibrated sticks and
triggers, separate trigger clicks, rumble, and player LEDs.

## Install

You’ll need a C compiler, Linux userspace headers, CMake 3.16+, pkg-config,
and the libusb development package (`libusb` on Arch/CachyOS,
`libusb-1.0-0-dev` on Debian/Ubuntu, or `libusb1-devel` on Fedora).

```sh
./install.sh
~/.local/bin/nso-gc --version
~/.local/bin/nso-gc
```

The installer builds the tool and installs it under `~/.local` as your user.
Rerun it to update. To remove it, run `./install.sh --uninstall` from the
source directory. If you installed with `--prefix /absolute/path`, use the
same prefix when removing it.

To build and test without installing:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/nso-gc
```

## Play

- Plug in each pad with a USB data cable. Connect them one at a time to
  choose the bridge’s player order. The number of lit LEDs matches its slot.
- Select **NSO GameCube Controller (nso-gc)** in your game. Players 2–4 have
  their player number appended to the name. Assign the pads to the game’s
  player slots in its controller settings.
- In Dolphin, use **Standard Controller**. Bind trigger travel to **L-Analog**
  and **R-Analog**, and bind the clicks separately to **L** and **R**.
- **ZL** and **Z** are left and right shoulder buttons. **C** maps to
  Select/Back, **Home** to Guide, and **Capture** to Record/Share (`misc1`
  in SDL3). The game decides what Capture does.

Unplugging a pad releases its inputs. Reconnecting to the same USB port
restores its slot during the same run if that slot is still available.
Press Ctrl+C to stop the bridge.

For `FF_RUMBLE`, the bridge uses the larger of the strong channel and half
the weak channel. The strongest active effect wins. Intermediate levels
alternate motor pulses with delta-sigma modulation at a nominal 4 ms interval.
Full strength runs continuously and zero stops the motor.

## Device access

The installer checks access to the controller and `/dev/uinput`. Plug in the
controller and run `~/.local/bin/nso-gc --check-access` to check again. If both
checks pass, your existing permissions are sufficient. Steam’s udev rules
can already cover both devices.

- **USB permission error:** From the source directory, run
  `sudo install -m 0644 udev/70-nso-gc.rules /etc/udev/rules.d/`, then
  `sudo udevadm control --reload-rules` and reconnect the controller.
- **Missing `/dev/uinput`:** Run `sudo modprobe uinput`. If you need it loaded
  at boot, copy `modules-load.d/nso-gc.conf` into `/etc/modules-load.d/`.
- **`/dev/uinput` permission error:** Run
  `sudo install -m 0644 udev/70-nso-gc-uinput.rules /etc/udev/rules.d/`, then
  `sudo udevadm control --reload-rules` and
  `sudo udevadm trigger --subsystem-match=misc --sysname-match=uinput`.
- **Controller busy:** Close the app using the physical controller. The
  bridge retries automatically.

The fallback files are also under `~/.local/share/doc/nso-gc/linux/` after
a default install. If you set them up manually, remove those copies from
`/etc/udev/rules.d/` and `/etc/modules-load.d/` separately when uninstalling.

## Diagnostics

Use `--monitor` to see live button and axis values, or `--rumble-test` to
send a one-second rumble command. Both open the first available controller.
Stop the bridge and connect only the pad you want to test.

Version 0.1.0 was tested with one physical controller and four simulated
controllers.

## AI disclosure

This project uses AI assistance for development, testing, and documentation.

## Credits

The uinput and force-feedback code was adapted from
[Wii U GameCube Adapter for Linux](https://github.com/TheCraZyDuDee/Wii-U-GameCube-Adapter-for-Linux).
See [LICENSE](LICENSE) for its MIT notice.

USB behavior was checked against [Linux hid-nintendo](https://code.googlesource.com/linux/torvalds/linux/+/refs/heads/master/drivers/hid/hid-nintendo.c),
[SDL’s Switch 2 driver](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_switch2.c),
and the [Switch 2 controller protocol notes](https://github.com/ndeadly/switch2_controller_research).
