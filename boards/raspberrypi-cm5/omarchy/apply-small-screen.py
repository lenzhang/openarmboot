#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Apply the TypixDeck display profile to Omarchy's Lua-based desktop config."""

import argparse
import json
from pathlib import Path
import re


DISPLAY = """\
-- TypixDeck 1024×768 panel. At 4/3× it has a 768×576 logical desktop.
hl.monitor({ output = "DPI-1", mode = "preferred", position = "auto", scale = 4 / 3 })
hl.env("GDK_SCALE", "1")
hl.env("XCURSOR_SIZE", "32")
hl.env("HYPRCURSOR_SIZE", "32")
hl.config({
  cursor = { no_hardware_cursors = 1 },
  general = { gaps_in = 3, gaps_out = 6 },
})
"""


def apply(config: Path) -> None:
    hypr = config / "hypr/hyprland.lua"
    profile = config / "hypr/typixdeck.lua"
    shell = config / "omarchy/shell.json"
    foot = config / "foot/foot.ini"

    hypr_config = hypr.read_text()
    if 'require("hypr.monitors")' not in hypr_config:
        raise ValueError("Expected the Omarchy Hyprland Lua configuration")
    load_profile = 'require("hypr.typixdeck")'
    if load_profile not in hypr_config.splitlines():
        hypr_config = f"{hypr_config.rstrip()}\n\n{load_profile}\n"

    bar_config = json.loads(shell.read_text())
    if bar_config.get("version") != 1:
        raise ValueError("Expected Omarchy shell configuration version 1")
    layout = bar_config["bar"]["layout"]
    visible = {
        "left": {"omarchy.menu", "omarchy.workspaces"},
        "center": {"omarchy.clock"},
        "right": {"omarchy.network", "omarchy.audio", "omarchy.monitor", "omarchy.power"},
    }
    for section, widgets in visible.items():
        layout[section] = [item for item in layout[section] if item["id"] in widgets]
    if not any(item["id"] == "omarchy.monitor" for item in layout["right"]):
        layout["right"].append({"id": "omarchy.monitor"})
    for clock in layout["center"]:
        clock["format"] = "HH:mm"
    for item in layout["right"]:
        if item["id"] == "omarchy.power":
            item["showPercentage"] = True

    terminal = foot.read_text()
    terminal = re.sub(r"^(font=[^\r\n]*:size=)[0-9.]+", r"\g<1>12", terminal, flags=re.M)
    terminal = re.sub(r"^pad=\d+x\d+$", "pad=8x8", terminal, flags=re.M)

    profile.write_text(DISPLAY)
    hypr.write_text(hypr_config)
    shell.write_text(json.dumps(bar_config, indent=2) + "\n")
    foot.write_text(terminal)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", nargs="?", type=Path, default=Path.home() / ".config")
    args = parser.parse_args()
    apply(args.config)
