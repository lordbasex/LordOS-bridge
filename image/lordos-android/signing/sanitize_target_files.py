#!/usr/bin/env python3
"""Turn a build-side target-files zip into one the signing side may hand to its releasetools.

The build user controls every byte of the input. The releasetools read META/ as configuration: tool paths
(avb_avbtool, ext_mkuserimg, ...), extra tool arguments, device extensions (META/releasetools.py,
tool_extensions) and per-APEX sign_tool commands. Any of those would run build-side code as the signing user,
next to the keys. So, fail closed:

- partition trees (SYSTEM/, VENDOR/, ...) are copied as data; nothing may sit beneath a symlink entry;
- IMAGES/ and OTA/ are dropped (images are rebuilt on the signing side and then checked);
- META/ keeps only an allowlist of data files; Python files and anything named releasetools are dropped;
- META/misc_info.txt is rewritten from signing/misc_info.allow: unknown keys abort, every value is checked,
  every tool key is forced to the trusted otatools name;
- META/apexkeys.txt loses sign_tool and every path must be a plain name;
- unpacked APEX payload trees (<PART>/.../apex/<dir>/..., left by a TEST flatten in the build's $OUT) are
  dropped, and so are their META/*filesystem_config.txt lines: flatten_target_files.py makes them again from
  the SIGNED APEXes, never from the build's unsigned payloads.

Usage: sanitize_target_files.py <allowlist> <in.zip> <out.zip>   (run with python3 -I)
"""
import re
import sys
import zipfile

PARTITIONS = {"SYSTEM", "VENDOR", "PRODUCT", "SYSTEM_EXT", "ODM", "VENDOR_DLKM", "ODM_DLKM", "SYSTEM_DLKM", "ROOT"}
# Boot, recovery and OTA trees: lord-droid boots no kernel or ramdisk (no_boot=true, no_recovery=true)
DROPPED_TOP = {"IMAGES", "OTA", "PREBUILT_IMAGES", "RADIO", "BOOT", "INIT_BOOT", "VENDOR_BOOT", "RECOVERY"}
# META files a container image does not use; dropped, never handed to the releasetools (liblz4.so is code)
META_DROPPED = re.compile(r"^META/(boot_filesystem_config\.txt|fastboot-info\.txt|liblz4\.so|apex_info\.pb|"
                          r"update_engine_config\.txt|zucchini_config\.txt)$")
META_FILES = re.compile(r"^META/(misc_info\.txt|apkcerts\.txt|apexkeys\.txt|"
                        r"([a-z_]+_)?filesystem_config\.txt|([a-z_]+_)?file_contexts\.bin|"
                        r"dynamic_partitions_info\.txt|ab_partitions\.txt|otakeys\.txt)$")
# Tool keys are never taken from the input; they always name the trusted otatools binaries on PATH.
# Dropped from misc_info: device extensions (code), and OTA/recovery keys beyond ours (extra_*_keys name source-tree
# key paths, e.g. LineageOS's recovery key; the signed image's OTA certificates must be ours alone)
DROPPED_MISC = {"tool_extensions", "extra_recovery_keys", "extra_ota_keys"}
FORCED_TOOLS = {"avb_avbtool": "avbtool", "ext_mkuserimg": "mkuserimg_mke2fs", "lpmake": "lpmake"}
ARG_FLAGS = {  # flag -> value pattern, for *_args keys
    "--prop": r"[A-Za-z0-9_.-]+:[A-Za-z0-9_.:/+-]*",
    "--hash_algorithm": r"sha(256|512)",
    "--rollback_index": r"[0-9]+",
    "--os_version": r"[0-9.]+",
    "--os_patch_level": r"[0-9]{4}-[0-9]{2}(-[0-9]{2})?",
    "--header_version": r"[0-9]+",
}
SAFE_NAME = re.compile(r"^[A-Za-z0-9_.@+-]+$")
# A directory inside an APEX folder (only .apex/.capex files belong there) is an unpacked payload tree.
PAYLOAD_TREE = re.compile(r"^(SYSTEM|VENDOR|PRODUCT|SYSTEM_EXT|ODM)/(?:system_ext/|product/)?apex/[^/]+/")
FSC_PREFIX = {"SYSTEM": "system/", "VENDOR": "vendor/", "PRODUCT": "product/", "SYSTEM_EXT": "system_ext/",
              "ODM": "odm/"}
# fs_config writes directories without a trailing slash: "system/apex/com.x 0 0 755 ..." is the tree itself
PAYLOAD_LINE = re.compile(r"^(?:system|vendor|product|system_ext|odm)/(?:system_ext/|product/)?apex/"
                          r"[^/ ]+(?<!\.apex)(?<!\.capex)[/ ]")


class Refused(Exception):
    pass


def load_allow(path):
    rules = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            key, kind = line.split(None, 1)
            rules.append((re.compile("^" + key + "$"), kind.strip()))
    return rules


VALUE = {
    "BOOL": r"(true|false)?",
    "INT": r"[0-9]*",
    "FS": r"(ext4|erofs|f2fs|squashfs)?",
    "WORD": r"[A-Za-z0-9_.+-]*",
    "LIST": r"[A-Za-z0-9_. +-]*",
    "FLAG": r"(-[sS])?",
    "PATH": r"[A-Za-z0-9_./+-]*",
    "CSV": r"[0-9,]*",
    "MOUNTOPTS": r"([a-z0-9]+=[a-z0-9_=,]*)?",
}


def check_args(key, value):
    toks = value.split()
    i = 0
    while i < len(toks):
        flag = toks[i]
        if flag not in ARG_FLAGS or i + 1 >= len(toks) or not re.fullmatch(ARG_FLAGS[flag], toks[i + 1]):
            raise Refused(f"misc_info {key}: argument {flag!r} not allowed")
        i += 2


def rewrite_misc_info(data, rules):
    out = []
    for line in data.decode("utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        if "=" not in line:
            raise Refused(f"misc_info: malformed line {line!r}")
        key, value = line.split("=", 1)
        if key in FORCED_TOOLS or key in DROPPED_MISC:
            continue  # replaced below / dropped
        kind = next((k for rx, k in rules if rx.match(key)), None)
        if kind is None:
            raise Refused(f"misc_info: key {key!r} is not in the signing allowlist")
        if kind == "ARGS":
            check_args(key, value)
        elif kind == "PATH":
            if not re.fullmatch(VALUE["PATH"], value) or value.startswith("/") or ".." in value.split("/"):
                raise Refused(f"misc_info {key}: path {value!r} not allowed")
        elif kind == "MUSTBEFALSE":
            if value not in ("", "false"):
                raise Refused(f"misc_info {key}={value}: not supported by the signing side (fail closed)")
        elif not re.fullmatch(VALUE[kind], value):
            raise Refused(f"misc_info {key}: value {value!r} is not {kind}")
        out.append(f"{key}={value}")
    out += [f"{k}={v}" for k, v in FORCED_TOOLS.items()]
    return ("\n".join(out) + "\n").encode()


def rewrite_apexkeys(data):
    out = []
    for line in data.decode("utf-8").splitlines():
        if not line.strip():
            continue
        fields = dict(re.findall(r'(\w+)="([^"]*)"', line))
        for k in ("name", "public_key", "private_key", "container_certificate", "container_private_key"):
            v = fields.get(k, "")
            if v and v != "PRESIGNED" and (v.startswith("/") or ".." in v.split("/")
                                          or not re.fullmatch(r"[A-Za-z0-9_./@+-]+", v)):
                raise Refused(f"apexkeys: {k}={v!r} not allowed")
        if not SAFE_NAME.match(fields.get("name", "")):
            raise Refused(f"apexkeys: bad name in {line!r}")
        keep = {k: fields[k] for k in ("name", "public_key", "private_key", "container_certificate",
                                       "container_private_key", "partition") if k in fields}
        out.append(" ".join(f'{k}="{v}"' for k, v in keep.items()))  # sign_tool and unknown fields dropped
    return ("\n".join(out) + "\n").encode()


def check_apkcerts(data):
    for line in data.decode("utf-8").splitlines():
        for k, v in re.findall(r'(\w+)="([^"]*)"', line):
            if k in ("certificate", "private_key") and v and v != "PRESIGNED" and v != "EXTERNAL" and (
                    v.startswith("/") or ".." in v.split("/") or not re.fullmatch(r"[A-Za-z0-9_./@+-]+", v)):
                raise Refused(f"apkcerts: {k}={v!r} not allowed")
    return data


def check_otakeys(data):
    """OTA key list (sign_target_files_apks -o maps each through our key map): plain relative paths only."""
    for k in data.decode("utf-8").split():
        if k.startswith("/") or ".." in k.split("/") or not re.fullmatch(r"[A-Za-z0-9_./@+-]+\.x509\.pem", k):
            raise Refused(f"otakeys: {k!r} not allowed")
    return data


def drop_payload_lines(data):
    """fs_config lines of unpacked payload trees go with the trees (see PAYLOAD_TREE)."""
    keep = [l for l in data.decode("utf-8").splitlines(True) if not PAYLOAD_LINE.match(l)]
    return "".join(keep).encode()


def is_symlink(info):
    return (info.external_attr >> 16) & 0o170000 == 0o120000


def sanitize(allow, src, dst):
    rules = load_allow(allow)
    dropped = []
    with zipfile.ZipFile(src) as zin:
        infos = zin.infolist()
        links = {i.filename.rstrip("/") for i in infos if is_symlink(i)}
        names = set()
        with zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED, allowZip64=True) as zout:
            for i in infos:
                name = i.filename
                parts = name.rstrip("/").split("/")
                if name.startswith("/") or ".." in parts or "\\" in name:
                    raise Refused(f"unsafe entry {name!r}")
                if name in names:
                    raise Refused(f"duplicate entry {name!r}")
                names.add(name)
                for n in range(1, len(parts)):
                    if "/".join(parts[:n]) in links:
                        raise Refused(f"{name!r} sits beneath a symlink entry")
                top = parts[0]
                if PAYLOAD_TREE.match(name):
                    dropped.append(name)
                    continue
                if top in DROPPED_TOP or name.endswith(".py") or "releasetools" in name.lower():
                    dropped.append(name)
                    continue
                if top == "META":
                    if i.is_dir():
                        continue
                    if META_DROPPED.match(name):
                        dropped.append(name)
                        continue
                    if not META_FILES.match(name):
                        raise Refused(f"META file {name!r} is not in the signing allowlist")
                    data = zin.read(i)
                    if name == "META/misc_info.txt":
                        data = rewrite_misc_info(data, rules)
                    elif name == "META/apexkeys.txt":
                        data = rewrite_apexkeys(data)
                    elif name == "META/apkcerts.txt":
                        data = check_apkcerts(data)
                    elif name == "META/otakeys.txt":
                        data = check_otakeys(data)
                    elif name.endswith("filesystem_config.txt"):
                        data = drop_payload_lines(data)
                    zout.writestr(zipfile.ZipInfo(name, i.date_time), data)
                    continue
                if top not in PARTITIONS:
                    raise Refused(f"top-level {top!r} is not a known partition tree")
                with zin.open(i) as r, zout.open(i, "w") as w:
                    while chunk := r.read(1 << 20):
                        w.write(chunk)
            if "META/misc_info.txt" not in names:
                raise Refused("no META/misc_info.txt")
    for d in dropped:
        print(f"dropped: {d}")


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    try:
        sanitize(*sys.argv[1:])
    except (Refused, KeyError, ValueError, zipfile.BadZipFile) as e:
        sys.exit(f"sanitize: refused: {e}")


if __name__ == "__main__":
    main()
