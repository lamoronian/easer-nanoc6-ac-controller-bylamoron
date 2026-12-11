# Bundled firmware

`tools\bundle_firmware.ps1` fills this folder from the last `tools\build.ps1 compile`: `bootloader.bin`, `partitions.bin`, `boot_app0.bin`, `app.bin` and `manifest.json`. The app ships them and writes them to the board from its "Flash" tab. Only this file is committed; the images and the manifest are not.
