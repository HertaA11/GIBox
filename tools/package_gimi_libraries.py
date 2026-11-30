"""Build the default GIMI component assets from the locked upstream snapshot."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parents[1] / "third_party/gimi-libraries"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def document(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def tool(variable, *names):
    override = os.environ.get(variable)
    for name in [override] if override else names:
        if binary := shutil.which(name):
            return binary
    raise ValueError(f"Install {' or '.join(names)}, or point {variable} to the host executable")


def ini_lines(path):
    for raw in path.read_text(encoding="utf-8-sig").splitlines():
        line = raw.strip()
        if line and not line.startswith(";"):
            yield line


def active_inis(root, entrypoints, locked):
    selected = {}

    def include(path):
        path = path.resolve()
        relative = path.relative_to(root).as_posix()
        if relative in selected:
            return
        if relative not in locked or path.suffix.lower() != ".ini":
            raise ValueError(f"Missing locked INI dependency {relative}")
        selected[relative] = path
        use_includes = False
        for line in ini_lines(path):
            if line.startswith("["):
                use_includes = line.lower().startswith("[include")
            elif use_includes:
                key, _, value = line.partition("=")
                if key.strip().lower() == "include":
                    include(path.parent / value.strip().strip('"').replace("\\", "/"))

    for path in entrypoints:
        include(root / path)
    return list(selected.values())


def shaders(root, inis):
    seen = set()
    for ini in inis:
        namespace = ini.relative_to(root).as_posix().replace("/", "\\").lower()
        section = ""
        for line in ini_lines(ini):
            if line.startswith("["):
                section = line[1:].partition("]")[0].strip().lower()
                continue
            key, equals, value = line.partition("=")
            if not equals:
                continue
            key, value = key.strip().lower(), value.strip().strip('"')
            if not section and key == "namespace":
                namespace = value.lower()
            if section.startswith("resource") and key == "filename":
                raise ValueError(f"{ini.name} {section} needs offline texture or buffer packaging")
            prefix = next((p for p in ("customshader", "builtincustomshader") if section.startswith(p)), "")
            if not prefix or key not in {"vs", "ps"} or value.lower() == "null":
                continue
            name = f"{prefix}\\{namespace}\\{section[len(prefix):]}"
            if (name, key) in seen:
                continue
            seen.add((name, key))
            yield name, key, (ini.parent / value.replace("\\", "/")).resolve()


def package(output):
    lock_path = ROOT / "upstream.json"
    lock = json.loads(lock_path.read_text(encoding="utf-8"))
    locked = lock["files"]
    if lock["format"] != 1:
        raise ValueError("Unknown GIMI source snapshot format")
    for path, expected in locked.items():
        if digest((ROOT / path).read_bytes()) != expected:
            raise ValueError(f"Upstream source checksum changed for {path}")
    inis = active_inis(ROOT, lock["entrypoints"], locked)
    compiler = tool("GIBOX_GLSLANG", "glslang", "glslangValidator")
    validator = tool("GIBOX_SPIRV_VAL", "spirv-val")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gibox-libraries-", dir=output) as scratch:
        pack = Path(scratch) / "gimi-libraries"
        pack.mkdir()
        shutil.copyfile(lock_path, pack / "upstream.json")
        for name in locked:
            dest = pack / "sources" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, dest)

        includes = []
        for i, ini in enumerate(inis):
            name = f"source-{i}.ini"
            path = ini.relative_to(ROOT / "Libraries").as_posix().replace("/", "\\")
            shutil.copyfile(ini, pack / name)
            includes.append({"file": name, "path": path})

        modules = []
        for section, stage, source in shaders(ROOT, inis):
            if source.relative_to(ROOT).as_posix() not in locked or source.suffix.lower() != ".hlsl":
                raise ValueError(f"Missing locked HLSL source for {section} {stage}")
            name = f"shaders/{len(modules)}.spv"
            dest = pack / name
            dest.parent.mkdir(exist_ok=True)
            gl_stage, macro = ("vert", "VERTEX_SHADER") if stage == "vs" else ("frag", "PIXEL_SHADER")
            subprocess.run([compiler, "-D", "-V", "--target-env", "vulkan1.1", "-e", "main",
                            "--auto-map-locations", "--hlsl-iomap", f"-D{macro}=1",
                            f"-I{ROOT / 'Libraries'}", "-S", gl_stage, "-o", str(dest), str(source)], check=True)
            subprocess.run([validator, "--target-env", "vulkan1.1", str(dest)], check=True)
            code = dest.read_bytes()
            if not 20 <= len(code) <= (4 << 20) or len(code) % 4 or code[:4] != b"\x03\x02\x23\x07":
                raise ValueError(f"Invalid SPIR-V for {section} {stage}")
            modules.append({"section": section, "stage": stage, "file": name, "bytes": len(code),
                            "crc32": zlib.crc32(code)})
        if not modules:
            raise ValueError("The default public library has no compiled shaders")

        # The game loads the same component format it uses for the external Libraries directory.
        identity = hashlib.sha256(lock_path.read_bytes())
        for module in modules:
            identity.update((pack / module["file"]).read_bytes())
        generation = identity.hexdigest()
        document(pack / "texture.json", {
            "format": "gibox-texture-mod", "version": 3, "name": "gimi-libraries", "generation": generation,
            "character": {"id": 10000000}, "variants": {"vars": [], "default": {}}, "textures": [],
            "diag": {"format": "gibox-texture-diag", "version": 1, "name": "gimi-libraries", "ini": "Libraries.ini",
                     "character": 10000000, "rules": [], "resources": [], "variables": []},
            "gpuComponent": 1, "gpuIncludes": includes, "gpuShaderVersion": 1, "gpuShaders": modules,
            "librarySignature": generation, "upstream": lock["commit"], "components": lock["components"],
        })
        entries = {}
        for path in sorted(pack.rglob("*")):
            if path.is_file():
                data = path.read_bytes()
                entries[path.relative_to(pack).as_posix()] = {"bytes": len(data), "sha256": digest(data)}
        document(pack / "deploy.json", {"version": 1, "generation": generation, "files": entries})
        dest = output / pack.name
        if dest.exists():
            shutil.rmtree(dest)
        pack.rename(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    try:
        package(parser.parse_args().output.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"GIMI library packaging failed: {error}\n")
