# Studio Display XDR Windows Camera Driver

A **user-mode camera driver** that makes the camera of the Apple **Studio Display XDR** (USB `05AC:1116`) work on **Windows 11**,
including **Center Stage** (auto-framing, done by the display itself) and **zoom**, with controls in *Settings > Bluetooth & devices > Cameras*.

Part of the [OpenBoot](https://github.com/OpenBootProject/OpenBoot) effort to run Windows on Apple hardware.
No kernel driver, no Test Mode, Secure Boot can stay on.

> **Status: working, early.** Verified on one machine (Windows 11 26300, x64) with two displays at the same time.
> Not yet tested: Teams / Zoom / Chrome / OBS, sleep and resume, long-running stability, DirectShow-only apps.

## What works

| | |
|---|---|
| Live video from the display camera | 1920x1080 NV12, about 29 fps, both displays at once |
| Center Stage (auto-framing) | on/off from Settings or `csctl`, per display |
| Zoom | 100 (widest) to 600, from Settings or `csctl`, per display (only while auto-framing is off) |
| Windows Camera app, Settings preview | yes |
| Settings > Cameras controls | zoom slider and auto-framing toggle |

Not supported yet: Desk View and the metadata camera (other USB interfaces of the display), microphone/speaker extras,
brightness (see `tools/brightness`, experimental), firmware update.

## How it works (short)

1. The display (an A13 inside) does the framing and tracking itself, but **only on the HEVC stream of USB configuration 3**.
   Windows selects configuration 1 by default, so the installer sets `OriginalConfigurationValue = 2` for the display.
2. The camera interface (`MI_00`) is bound to the inbox `winusb.sys` through an INF with `Class = Camera`. No kernel code of ours.
3. The INF registers a **Frame Server custom media source** (`xdrcamsrc.dll`, COM class `{7B1F3E52-9C4A-4D8E-A6B3-2F50C8D9E147}`)
   through `CustomCaptureSourceClsid`. It talks to the display with WinUSB: UVC probe/commit for the HEVC format, isochronous
   endpoint streaming, UVC payload reassembly, and decoding.
4. HEVC (10-bit 4:2:0) is decoded by `hevcdec.dll`, a small HEVC-only build of FFmpeg's libavcodec (LGPL), into NV12 and
   handed to the Windows camera service, so every Media Foundation app sees an ordinary camera.
5. Controls are UVC requests on the Camera Terminal: ROI selector `0x14` (bit `0x20` of byte 8 = auto-framing) and zoom `0x0B`.
   The source answers the Windows property queries (`IKsControl`: extended camera control zoom, digital window caps and
   digital window = auto-framing) so Settings draws the controls.


## Install

Download `StudioDisplayXdrCamera-Setup-<version>.exe` from the releases and run it (it asks for administrator rights).
The Setup program installs the driver and adds the project's signing certificate to Trusted Root / Trusted Publisher **only if it is not
already there**, so no Test Mode is needed. Uninstall from *Settings > Apps*: it removes the driver, its files and registry keys, returns the
display to its original USB configuration, and removes the certificate only if this Setup added it. Log: `C:\ProgramData\XdrCam\install.log`.

**Security note.** Trusting the project certificate means that whoever holds its private key can sign code your PC accepts.
The key lives only in the organization's CI secrets. If you do not want that,
build and sign with your own certificate instead.

## Build from source

Needs the Windows Driver Kit environment (MSVC `cl`, `Inf2Cat`; the EWDK works), Inno Setup 6 and a `hevcdec.dll` ([src/decoder/BUILD.md](src/decoder/BUILD.md)).
Releases are built by the GitHub Actions workflow with the organization's key. For your own build use your own certificate:

```powershell
scripts\new-cert.ps1 -Out .\cert -Password <pfx password>      # your own key (never commit it)
$env:PFX_PASSWORD = '<pfx password>'
scripts\env-ewdk.cmd C:\path\to\ewdk-env.cmd                    # in cmd: compiler environment
scripts\build.cmd C:\path\to\hevcdec.dll cert\xdrcam-dev.pfx    # -> build\pkg
scripts\install.ps1 -Package .\build\pkg -Cert .\cert\xdrcam-dev.cer    # elevated; or build the installer with installer\setup.iss
```
## Controls

```powershell
csctl status
csctl auto on|off         # Center Stage for all displays
csctl zoom 100..600       # 100 = widest
```

Settings values are stored per display in `HKLM\SOFTWARE\XdrCam` (`AutoFraming_<id>`, `Zoom_<id>`; plain `AutoFraming`/`Zoom` are the defaults).
While auto-framing is **on**, the display chooses the crop itself and ignores zoom.

## Repository layout

```
src/driver        camera source DLL (xdrcamsrc.cpp) and INF
src/decoder       HEVC decoder wrapper (FFmpeg) and its build notes
src/tools         csctl (controls), mfcap (test capture), vcamtool (experiment)
tools/usb         USB / UVC probing tools used for the reverse engineering
tools/brightness  experimental HID brightness tool (read-only by default)
scripts           certificate, build, sign, install, uninstall, versioning`ninstaller         Inno Setup script for the Setup program`ncerts             public signing certificate (the private key is never in the repository)`n.github/workflows  signed release build
```

## Disclaimer

Independent project, not affiliated with or endorsed by Apple. "Apple", "Studio Display" and "Center Stage" are trademarks of Apple Inc.
Interoperability work only: the USB behaviour was observed on hardware the author owns and by analysing software on the author's own machines.
Use at your own risk; it changes USB configuration and installs a driver package and a trusted certificate on your machine.

## License

Code in this repository: MIT, see [LICENSE](LICENSE). The decoder is built from FFmpeg (LGPL 2.1+), configured without GPL parts;
if you distribute `hevcdec.dll` you must follow the LGPL, see [src/decoder/BUILD.md](src/decoder/BUILD.md).
