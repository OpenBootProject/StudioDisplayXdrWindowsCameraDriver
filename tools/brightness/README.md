# Brightness (experimental)

The display's brightness is a USB HID feature report, not DDC/CI.
On the tested displays: HID interface `MI_0E`, top-level collection 1 (usage page `0x80`, usage `1`), feature report ID 1, 7 bytes:
report id `01`, then a 32-bit little-endian value `v`, then two zero bytes. The range 400..60000 comes from the open-source `asdbctl`
project; the value read on the tested units was 60000 (= 100%).

```powershell
.\brightness.ps1 get          # read-only
.\brightness.ps1 set 30000    # writes the feature report - NOT yet verified on hardware
```
