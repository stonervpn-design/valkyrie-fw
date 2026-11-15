#!/usr/bin/env python3
"""
Ship fal_embedded plugins to the SD resources tree.

WHY: this fork's scripts/fbt_tools/fbt_extapps.py builds `fal_embedded=True`
plugins into build/<target>/.extapps/<app>/assets/plugins/ but never creates a
resources dist-entry for them, so they are NOT copied into the resources tree
(apps_assets/<app>/plugins/) and therefore never reach the SD card. The firmware
loads them at runtime from /ext/apps_assets/<app>/plugins/ (APP_ASSETS_PATH), so
without this step the device reports "Plugin not loaded / missing or outdated"
(e.g. every NFC protocol render plugin, incl. nfc_felica -> breaks FeliCa reads).

Non-embedded plugins (NFC card parsers, SubGHz decoders) are unaffected — they
already get apps_data dist-entries.

RUN THIS after `./fbt resources` (which builds the resources tree) and before
packaging with scripts/update.py. It then regenerates the Manifest so the
on-device updater actually installs the added files.

    ./fbt resources
    toolchain/<host>/bin/python3 scripts/ship_embedded_plugins.py build/f7-firmware-C
    # then: scripts/update.py generate -r build/f7-firmware-C/resources ...
"""
import glob
import os
import shutil
import subprocess
import sys

def main(build_dir: str) -> int:
    extapps = os.path.join(build_dir, ".extapps")
    resources = os.path.join(build_dir, "resources")
    if not os.path.isdir(resources):
        print(f"error: no resources tree at {resources} (run './fbt resources' first)")
        return 1

    shipped = 0
    for plugins_dir in glob.glob(os.path.join(extapps, "*", "assets", "plugins")):
        # .extapps/<app>/assets/plugins  ->  app id
        app = os.path.basename(os.path.dirname(os.path.dirname(plugins_dir)))
        dst = os.path.join(resources, "apps_assets", app, "plugins")
        fals = glob.glob(os.path.join(plugins_dir, "*.fal"))
        if not fals:
            continue
        os.makedirs(dst, exist_ok=True)
        for fal in fals:
            shutil.copy2(fal, os.path.join(dst, os.path.basename(fal)))
            shipped += 1
        print(f"  {app}: {len(fals)} embedded plugin(s) -> apps_assets/{app}/plugins/")

    if shipped == 0:
        print("no embedded plugins found to ship (nothing built?)")
        return 0

    print(f"shipped {shipped} embedded plugin(s); regenerating Manifest...")
    assets_py = os.path.join(os.path.dirname(os.path.abspath(__file__)), "assets.py")
    subprocess.run([sys.executable, assets_py, "manifest", resources], check=True)
    print("done.")
    return 0

if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: ship_embedded_plugins.py <build_dir e.g. build/f7-firmware-C>")
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
