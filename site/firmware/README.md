# Release firmware

`darkside.bin` is the DARKSIDE release app image (the release build's `lifepuck.bin`). `manifest.json` gives its version, exact byte size and lowercase SHA-256; install.html and update.html refuse the file unless both match. For a new release, replace `darkside.bin` and update all three manifest values together. The app is written at `0x30000`: the updater accepts only a 4 KB-aligned offset at or above `0x30000`, with the file contained entirely within the factory partition ending at `0x1E0000`.

Test the manifest and browser flow on hardware before publishing. Never add bootloader, partition-table, NVS, eFuse, or erase operations to this updater.
