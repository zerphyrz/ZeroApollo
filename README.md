# ZeroApollo

Stream a Windows PC to an Android phone or tablet running [Artemis](https://github.com/ClassicOldSong/moonlight-android), with no internet needed. The PC only has to share a network with the device: the same Wi-Fi, or the device's own hotspot.

ZeroApollo is based on [Apollo](https://github.com/ClassicOldSong/Apollo), which is based on [Sunshine](https://github.com/LizardByte/Sunshine).

## Get started

1. Run `ZeroApollo-Setup-<version>.exe` on the PC. It contains everything, including the controller and virtual display drivers.
2. Connect both devices to the same Wi-Fi, or turn on the tablet's hotspot and connect the PC to it.
3. Open ZeroApollo, choose a password, select **Connect a device** and scan the code with the tablet. Artemis must be installed on it.

Controllers connected to the tablet show up on the PC as Xbox 360 controllers, so games see them with or without Steam.

## What the installer changes in Windows

| Change | Why |
|---|---|
| Installs ViGEmBus and SudoVDA | Virtual controllers and the virtual display |
| Allows ZeroApollo in Windows Firewall, on all network types, for devices on the same network | Windows treats a hotspot as a public network and blocks incoming connections |
| Tells Windows to keep Wi-Fi networks that have no internet | Windows may otherwise leave the hotspot for another network |
| Turns off Wi-Fi power saving while plugged in | It causes stutter |
| Turns off the Apollo and Sunshine services, if installed | They use the same ports |

Uninstalling puts these settings back. The home page checks them, and its **Fix** button applies them again.

ZeroApollo also keeps the PC awake while it is plugged in. You can turn that off in the settings.

## Differences from Apollo

- One installer, one desktop window, and no online lookups for updates or cover images.
- Controllers are Xbox 360 by default. Choose DS4 in the settings for touchpad and motion controls.
- The PC announces itself again whenever its network changes, so Artemis finds it after it joins a hotspot.
- Every paired device can stream and control the PC. Permissions can be changed per device.
- The first password can only be set on the PC itself, not by others on the network.

## Good to know

- Windows 10 or newer, 64-bit, and a GPU with an H.264, HEVC or AV1 encoder. HDR needs Windows 11.
- Use a 5 GHz hotspot if the device offers it. 2.4 GHz is often too slow for smooth streaming.
- The installer is not code-signed, so Windows SmartScreen asks before running it.
- [Apollo's wiki](https://github.com/ClassicOldSong/Apollo/wiki) also applies to ZeroApollo's advanced settings.

## Build

GitHub Actions builds the installer on every push and tests it on Windows (`.github/workflows/build.yml`). Download it from the run's **ZeroApollo-Setup** artifact. To build it yourself, follow the same steps in an MSYS2 UCRT64 shell.

## License

[GPL-3.0](LICENSE), like Apollo and Sunshine. Bundled third-party software keeps its own license, see [NOTICE](NOTICE).
