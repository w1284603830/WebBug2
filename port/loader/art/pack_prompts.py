"""Validate the artists' source PNGs and produce a padded RGBA atlas, C++ index and RC input."""
import argparse
import json
import re
import string
from pathlib import Path

from PIL import Image, PngImagePlugin


def expected_ids():
    header=(Path(__file__).resolve().parent.parent/"src/sm2_keys.h").read_text(encoding="utf-8")
    named=header.split("static const Named t[] = {",1)[1].split("};",1)[0]
    keys=list(string.ascii_uppercase+string.digits)+[f"F{i}" for i in range(1,13)]+[f"Num{i}" for i in range(10)]
    keys+=re.findall(r'\{\s*(?:VK_\w+|kWheel\w+),\s*"(\w+)"',named)
    ids={"kbm/"+("mouse_" if key.startswith(("Mouse","Wheel")) else "key_")+key for key in keys}
    ids.update(("kbm/mouse_move", "kbm/key_UnboundEn", "kbm/key_UnboundZh"))
    directions=[base+suffix for base in ("lstick","rstick","dpad")
                for suffix in ("","_up","_down","_left","_right","_updown","_leftright")]
    for family,buttons in (("ps","cross circle square triangle l1 r1 l2 r2 l3 r3 options create touchpad"),
                           ("xbox","a b x y lb rb lt rt ls rs view menu")):
        ids.update(f"{family}/{name}" for name in buttons.split()+directions)
    return ids


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    manifest = json.loads((args.source/"manifest.json").read_text(encoding="utf-8-sig"))
    # The artist's manifest wraps the records: {"version", "cell_height", "band", "style", "icons": {...}}.
    if isinstance(manifest,dict) and isinstance(manifest.get("icons"),dict): manifest = manifest["icons"]
    if not isinstance(manifest,dict): raise ValueError("Expected a manifest keyed by group/icon")
    icons = sorted(manifest)
    expected=expected_ids()
    if set(icons)!=expected:
        raise ValueError(f"Manifest is missing {sorted(expected-set(icons))} or has unexpected IDs {sorted(set(icons)-expected)}")
    files = {p.relative_to(args.source).with_suffix("").as_posix() for p in args.source.glob("*/*.png")}
    if not icons or set(icons) != files or len(icons) != len(files):
        raise ValueError(f"Manifest and PNG set differ: {set(icons) ^ files}, or repeated IDs")
    width, pad = 2048, 8
    x = y = pad
    entries = []
    for slug in icons:
        if not re.fullmatch(r"(kbm/(key|mouse)_[A-Za-z0-9]+|(ps|xbox)/[a-z0-9_]+)", slug):
            raise ValueError(slug)
        record=manifest[slug]
        if (not isinstance(record,dict) or record.get("file") not in (slug+".png",slug.split("/")[1]+".png") or
                not isinstance(record.get("label"),str) or not record["label"]):
            raise ValueError(f"{slug}: expected file, w, h and label")
        with Image.open(args.source/(slug+".png")) as im:
            w,h = im.size
            if (record.get("w"),record.get("h"))!=(w,h):
                raise ValueError(f"{slug}: manifest dimensions differ from its PNG")
            # Widths vary: the mouse, triggers and stick variants are narrower or wider than 128. The index keeps each width.
            if im.format!="PNG" or im.mode!="RGBA" or h!=128 or w%8 or not 8<=w<=width-pad*2:
                raise ValueError(f"{slug}: expected straight RGBA PNG, height 128 and width in multiples of 8")
            # Untagged author PNGs use the agreed sRGB encoding. Reject a conflicting explicit profile.
            if im.info.get("icc_profile"):
                import io
                from PIL import ImageCms
                profile = ImageCms.ImageCmsProfile(io.BytesIO(im.info["icc_profile"]))
                if "srgb" not in ImageCms.getProfileDescription(profile).lower():
                    raise ValueError(f"{slug}: expected sRGB")
            if "gamma" in im.info and abs(im.info["gamma"]-0.45455)>0.01:
                raise ValueError(f"{slug}: unexpected PNG gamma")
            ink = im.getchannel("A").getbbox()
            if not ink or ink[1]<8 or ink[3]>120: raise ValueError(f"{slug}: ink outside rows 8..119")
            if ink[0]>8 or w-ink[2]>8: raise ValueError(f"{slug}: horizontal margin exceeds 8 pixels")
            if x+w+pad>width:
                x,y = pad,y+128+pad*2
            entries.append((slug,x,y,im.copy()))
            x += w+pad*2
    height = 1 << (y+128+pad-1).bit_length()
    if height > 4096: raise ValueError("Atlas exceeds 4096 pixels")
    atlas = Image.new("RGBA",(width,height))
    rows = []
    for slug,x,y,im in entries:
        atlas.paste(im,(x,y))
        rows.append(f'    {{"{slug}", {x}, {y}, {im.width}}},')
    out = args.output
    out.mkdir(parents=True,exist_ok=True)
    png = out/"prompt_atlas.png"
    meta = PngImagePlugin.PngInfo()
    meta.add(b"sRGB",b"\0")
    atlas.save(png,pnginfo=meta)
    (out/"prompt_index.inc").write_text("\n".join(rows)+"\n",encoding="ascii")
    ids = (Path(__file__).resolve().parent/"art_ids.h").as_posix()
    (out/"prompt_atlas.rc").write_text(f'#include "{ids}"\nART_PROMPT_ATLAS RCDATA "{png.resolve().as_posix()}"\n',encoding="utf-8")
    print(f"Packed {len(icons)} prompt icons, {width}x{height}")


if __name__ == "__main__":
    main()
