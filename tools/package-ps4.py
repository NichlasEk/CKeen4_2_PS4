#!/usr/bin/env python3
"""
Build and validate PlayStation 4 fPKG for Commander Keen 4 (Static Recomp).

Supports:
  - Standard / FTP edition  : Title ID CKEN01991 (/data/CKeen4/)
  - EutherPort edition      : Title ID CKEP01991 (/data/CKeen4/EutherPort/)

Zero copyrighted game files are bundled in public PKGs.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path


def find_pkgtool(sdk: Path) -> Path:
    candidates = [
        sdk / "bin/linux/PkgTool.Core",
        Path("/run/media/nichlas/Kingston1TB/ps4-scummvm/PkgTool.Core-linux-x64-0.2.231/PkgTool.Core"),
    ]
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return c
    raise SystemExit("Missing PkgTool.Core (checked OpenOrbis SDK and local ps4-scummvm)")


def find_create_fself(sdk: Path) -> Path:
    candidates = [
        Path(os.environ.get("CREATE_FSELF", "")),
        Path("/run/media/nichlas/Kingston1TB/ps4-scummvm/oo-deps/create-fself/cmd/create-fself/create-fself"),
        sdk / "bin/linux/create-fself",
    ]
    for c in candidates:
        if str(c) and c.is_file() and os.access(c, os.X_OK):
            return c
    raise SystemExit("Missing create-fself tool")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--eutherport", action="store_true", help="Package EutherPort edition (CKEP01991)")
    ap.add_argument("--elf", type=Path, default=None, help="Path to keen4_recomp.elf")
    ap.add_argument("--out-dir", type=Path, default=None, help="Output directory (default: dist/)")
    args = ap.parse_args()

    repo = Path(__file__).resolve().parents[1]
    sdk = Path(os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
    pkg_tool = find_pkgtool(sdk)
    fself_tool = find_create_fself(sdk)

    if args.eutherport:
        title = "Commander Keen 4 EutherPort"
        title_id = "CKEP01991"
        content_id = "IV0000-CKEP01991_00-CKEEN4EUTHERPORT"
        build_dir = repo / "build-ps4-eutherport"
        out_name = "CKeen4-PS4-EutherPort.pkg"
    else:
        title = "Commander Keen 4"
        title_id = "CKEN01991"
        content_id = "IV0000-CKEN01991_00-COMMANDERKEEN4PS"
        build_dir = repo / "build-ps4"
        out_name = "CKeen4-PS4-FTP.pkg"

    elf_path = args.elf or (build_dir / "keen4_recomp.elf")
    if not elf_path.is_file():
        raise SystemExit(f"Missing {elf_path} — build PS4 target first")

    dist_dir = args.out_dir or (repo / "dist")
    dist_dir.mkdir(parents=True, exist_ok=True)
    work_dir = build_dir / "pkg_work"
    work_dir.mkdir(parents=True, exist_ok=True)

    # Strip debug symbols before create-fself
    stripped_elf = work_dir / "keen4_stripped.elf"
    shutil.copyfile(elf_path, stripped_elf)
    subprocess.run(["llvm-strip", "--strip-debug", str(stripped_elf)], check=True)

    env = os.environ.copy()
    env["OO_PS4_TOOLCHAIN"] = str(sdk)
    extract_dir = work_dir / ".dotnet-extract"
    extract_dir.mkdir(parents=True, exist_ok=True)
    env["DOTNET_BUNDLE_EXTRACT_BASE_DIR"] = str(extract_dir)

    oelf_path = work_dir / "keen4.oelf"
    eboot_path = work_dir / "eboot.bin"
    subprocess.run(
        [
            str(fself_tool),
            f"-in={stripped_elf}",
            f"-out={oelf_path}",
            "--eboot",
            str(eboot_path),
            "--paid",
            "0x3800000000000011",
        ],
        env=env,
        check=True,
    )

    stage = Path(tempfile.mkdtemp(prefix="keen4-pkg-", dir=work_dir))
    files: list[str] = []

    def run(*cmd):
        subprocess.run([str(x) for x in cmd], cwd=stage, env=env, check=True)

    def copy(src: Path, rel: str):
        dst = stage / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        files.append(rel)

    copy(eboot_path, "eboot.bin")

    # Standard OpenOrbis runtime PRX modules
    hello = sdk / "samples/hello_world"
    for rel in ("sce_sys/about/right.sprx", "sce_module/libc.prx", "sce_module/libSceFios2.prx"):
        src = hello / rel
        if src.is_file():
            copy(src, rel)

    # Artwork (512x512 icon0.png + 1920x1080 pic1.png)
    icon = repo / "assets/icon0.png"
    pic1 = repo / "assets/pic1.png"
    if icon.is_file():
        copy(icon, "sce_sys/icon0.png")
    if pic1.is_file():
        copy(pic1, "sce_sys/pic1.png")

    # Embed fflate 0.8.2 into installer.html + include fflate-LICENSE in EutherPort build
    if args.eutherport:
        html_src = repo / "eutherport/installer.html"
        fflate_js = repo / "eutherport/fflate-0.8.2.js"
        fflate_lic = repo / "eutherport/fflate-LICENSE"
        if not (html_src.is_file() and fflate_js.is_file() and fflate_lic.is_file()):
            raise SystemExit("Missing eutherport/installer.html, fflate-0.8.2.js, or fflate-LICENSE")
        html_out = stage / "installer.html"
        html_out.write_text(
            html_src.read_text(encoding="utf-8").replace(
                "/* EMBED_FFLATE */", fflate_js.read_text(encoding="utf-8")
            ),
            encoding="utf-8",
        )
        files.append("installer.html")
        copy(fflate_lic, "licenses/fflate-LICENSE")

    # Generate param.sfo
    sfo = stage / "sce_sys/param.sfo"
    sfo.parent.mkdir(parents=True, exist_ok=True)
    run(pkg_tool, "sfo_new", sfo)
    for key, kind, size, val in [
        ("APP_TYPE", "Integer", "4", "1"),
        ("APP_VER", "Utf8", "8", "01.00"),
        ("ATTRIBUTE", "Integer", "4", "0"),
        ("CATEGORY", "Utf8", "4", "gd"),
        ("CONTENT_ID", "Utf8", "48", content_id),
        ("DOWNLOAD_DATA_SIZE", "Integer", "4", "0"),
        ("SYSTEM_VER", "Integer", "4", "0"),
        ("TITLE", "Utf8", "128", title),
        ("TITLE_ID", "Utf8", "12", title_id),
        ("VERSION", "Utf8", "8", "01.00"),
    ]:
        run(pkg_tool, "sfo_setentry", sfo, key, "--type", kind, "--maxsize", size, "--value", val)
    files.append("sce_sys/param.sfo")

    # Generate GP4 XML
    project = ET.Element("psproject", fmt="gp4", version="1000")
    volume = ET.SubElement(project, "volume")
    ET.SubElement(volume, "volume_type").text = "pkg_ps4_app"
    ET.SubElement(volume, "volume_id").text = "PS4VOLUME"
    ET.SubElement(volume, "volume_ts").text = "2026-12-03 00:00:00"
    ET.SubElement(
        volume,
        "package",
        content_id=content_id,
        passcode="0" * 32,
        storage_type="digital50",
        app_type="full",
    )
    nodes = ET.SubElement(project, "files", img_no="0")
    dirs = ET.SubElement(project, "rootdir")
    for rel in files:
        ET.SubElement(nodes, "file", targ_path=rel, orig_path=str(stage / rel))
        parent = dirs
        for part in Path(rel).parts[:-1]:
            child = next((x for x in parent if x.get("targ_name") == part), None)
            if child is None:
                child = ET.SubElement(parent, "dir", targ_name=part)
            parent = child
    tree = ET.ElementTree(project)
    ET.indent(tree)
    tree.write(stage / "project.gp4", encoding="utf-8", xml_declaration=True)

    run(pkg_tool, "pkg_build", "project.gp4", stage)

    pkg_out = dist_dir / out_name
    shutil.copyfile(stage / f"{content_id}.pkg", pkg_out)
    run(pkg_tool, "pkg_validate", pkg_out)

    with pkg_out.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    manifest = {
        "package": str(pkg_out),
        "edition": "eutherport" if args.eutherport else "standard-ftp",
        "content_id": content_id,
        "title_id": title_id,
        "title": title,
        "size_bytes": pkg_out.stat().st_size,
        "sha256": digest,
        "contains_game_data": False,
        "file_count": len(files),
    }
    pkg_out.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    pkg_out.with_suffix(".pkg.sha256").write_text(f"{digest}  {pkg_out.name}\n")
    shutil.rmtree(stage, ignore_errors=True)
    print(f"Built & validated: {pkg_out} ({pkg_out.stat().st_size / (1024 * 1024):.2f} MB)")
    print(f"SHA-256: {digest}")


if __name__ == "__main__":
    main()
