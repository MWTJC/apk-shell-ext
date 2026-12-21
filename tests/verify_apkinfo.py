#!/usr/bin/env python3
"""Cross-check apkinfo.exe against aapt2 (M2 acceptance, docs/roadmap.md M2).

Compares package / versionCode / versionName / minSdk / targetSdk / native-code /
uses-permission / uses-feature / application-label for every APK given on the command line.

Usage:
    python tests/verify_apkinfo.py [--aapt2 PATH] [--apkinfo PATH] <apk> [<apk> ...]

Exit code 0 = all packages matched, 1 = differences found, 2 = harness error.
Differences are printed in a table so they can be triaged (ours may legitimately
show MORE than aapt2, e.g. permissions merged from sdk-23 variants).
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_AAPT2 = os.environ.get(
    "AAPT2", "E:/PROGRAMS/Android/Sdk/build-tools/36.0.0/aapt2.exe"
)
DEFAULT_APKINFO = os.environ.get("APKINFO", str(ROOT / "out" / "x64" / "apkinfo.exe"))


def run(aapt2: str, apk: Path) -> dict:
    out = subprocess.run(
        [aapt2, "dump", "badging", str(apk)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if out.returncode != 0:
        raise RuntimeError(f"aapt2 failed on {apk}: {out.stderr[:400]}")
    text = out.stdout
    data: dict = {"permissions": set(), "abis": set(), "features": set()}

    m = re.search(r"package: name='([^']*)' versionCode='([^']*)' versionName='([^']*)'", text)
    if m:
        data["package"] = m.group(1)
        data["versionCode"] = int(m.group(2) or 0)
        data["versionName"] = m.group(3)

    for key in ("sdkVersion", "minSdkVersion"):
        m = re.search(rf"{key}:'(\d+)'", text)
        if m:
            data["minSdk"] = int(m.group(1))
            break
    m = re.search(r"targetSdkVersion:'(\d+)'", text)
    if m:
        data["targetSdk"] = int(m.group(1))
    labels: dict[str | None, str] = {}
    for tag, value in re.findall(r"application-label(?:-([^:]+))?:'((?:[^'\\]|\\.)*)'", text):
        labels[tag if tag else None] = value
    if None in labels:
        data["labelDefault"] = labels[None]
    data["labels"] = labels
    data["label"] = labels.get(None)
    m = re.search(r"native-code: (.+)", text)
    if m:
        data["abis"] = set(re.findall(r"'([^']+)'", m.group(1)))
    for name in re.findall(r"uses-permission: name='([^']+)'", text):
        data["permissions"].add(name)
    # aapt2 会把"隐含特性"同时打两行：uses-feature 与 uses-implied-feature。
    # 后者是 aapt2 自己推的（默认 faketouch、方向、权限推 wifi），清单里没有，不参与比较。
    implied = set(re.findall(r"uses-implied-feature: name='([^']+)'", text))
    for line in text.splitlines():
        m = re.match(r"\s*uses-feature(-not-required)?: name='([^']+)'", line)
        if m and m.group(2) not in implied:
            data["features"].add((m.group(2), m.group(1) is None))
    return data


def ours(apkinfo: str, apk: Path) -> dict:
    out = subprocess.run(
        [apkinfo, "--json", str(apk)],
        capture_output=True,
        encoding="utf-8",
        errors="replace",
    )
    if out.returncode != 0:
        raise RuntimeError(f"apkinfo failed on {apk} (rc={out.returncode}): {out.stderr[:400]}")
    doc = json.loads(out.stdout)
    app = doc.get("app", {})
    return {
        "package": app.get("package"),
        "versionCode": app.get("versionCode", 0),
        "versionName": app.get("versionName"),
        "minSdk": app.get("minSdk", 0),
        "targetSdk": app.get("targetSdk", 0),
        "label": app.get("label"),
        "abis": set(app.get("abis", [])),
        "permissions": {p["name"] for p in doc.get("permissions", [])},
        "features": {(f["name"], bool(f.get("required", True))) for f in doc.get("features", [])},
        "icon": doc.get("icon", {}).get("source"),
        "elapsedMs": doc.get("diagnostics", {}).get("elapsedMs"),
    }


def _norm_lang(tag: str) -> str:
    tag = tag.lower()
    return {"in": "id", "iw": "he", "ji": "yi"}.get(tag, tag)


def target_locale() -> tuple[str, str]:
    """apkinfo 挑应用名用的语言：APKSX_LOCALE 覆盖，否则用 Windows 当前 UI 语言。"""
    tag = os.environ.get("APKSX_LOCALE", "").strip()
    if not tag and os.name == "nt":
        try:
            import ctypes

            langid = ctypes.windll.kernel32.GetUserDefaultUILanguage()
            buf = ctypes.create_unicode_buffer(85)
            ctypes.windll.kernel32.LCIDToLocaleName(langid, buf, 85, 0)
            tag = buf.value
        except Exception:
            tag = ""
    parts = [p for p in re.split(r"[-_]", tag) if p]
    if not parts:
        return "", ""
    lang = _norm_lang(parts[0])
    country = ""
    if len(parts) >= 2 and (re.fullmatch(r"[A-Za-z]{2}", parts[-1]) or re.fullmatch(r"\d{3}", parts[-1])):
        country = parts[-1].upper()
    return lang, country


def expected_label(data: dict, lang: str, country: str) -> str | None:
    """与 src/core/arsc.h 的 LocaleMatchScore 同规则：精确 lang-COUNTRY > 同语言无地区 >
    同语言其它地区 > 默认配置。"""
    labels = data.get("labels") or {}
    best, best_score, best_country = None, -1, ""
    for tag, value in labels.items():
        if not value:
            continue
        cfg_country = ""
        if tag is None:
            score = 1
        elif not lang:
            score = 0
        else:
            cfg_lang, _, cfg_country = tag.partition("-")
            if _norm_lang(cfg_lang) != lang:
                score = 0
            elif not cfg_country:
                score = 12
            elif country and cfg_country.upper() == country:
                score = 15
            else:
                score = 11
        cfg_country = cfg_country.upper()
        if (score > best_score
                or (score == best_score and best is not None
                    and (cfg_country, value) < (best_country, best))):
            best, best_score, best_country = value, score, cfg_country
    return best


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("apks", nargs="+")
    ap.add_argument("--aapt2", default=DEFAULT_AAPT2)
    ap.add_argument("--apkinfo", default=DEFAULT_APKINFO)
    args = ap.parse_args()

    if not Path(args.aapt2).exists():
        print(f"aapt2 not found: {args.aapt2}", file=sys.stderr)
        return 2
    if not Path(args.apkinfo).exists():
        print(f"apkinfo not found: {args.apkinfo}", file=sys.stderr)
        return 2

    lang, country = target_locale()
    failures = 0
    for raw in args.apks:
        apk = Path(raw)
        try:
            ref = run(args.aapt2, apk)
            if ref.get("labels"):
                ref["label"] = expected_label(ref, lang, country)
            got = ours(args.apkinfo, apk)
        except Exception as exc:  # noqa: BLE001 - harness reports everything
            print(f"{apk.name}: ERROR {exc}", file=sys.stderr)
            failures += 1
            continue

        diffs = []
        for key in ("package", "versionCode", "versionName", "minSdk", "targetSdk", "label"):
            if ref.get(key) != got.get(key):
                diffs.append(f"{key}: aapt2={ref.get(key)!r} ours={got.get(key)!r}")
        if ref["abis"] != got["abis"]:
            diffs.append(f"abis: aapt2={sorted(ref['abis'])} ours={sorted(got['abis'])}")
        if ref["permissions"] != got["permissions"]:
            only_ref = sorted(ref["permissions"] - got["permissions"])
            only_ours = sorted(got["permissions"] - ref["permissions"])
            diffs.append(f"permissions: only-aapt2={only_ref} only-ours={only_ours}")
        if ref["features"] != got["features"]:
            only_ref = sorted(ref["features"] - got["features"])
            only_ours = sorted(got["features"] - ref["features"])
            diffs.append(f"features: only-aapt2={only_ref} only-ours={only_ours}")

        status = "OK  " if not diffs else "DIFF"
        print(
            f"{status} {apk.name:<28} {got.get('package'):<28} "
            f"{got.get('versionName')} ({got.get('versionCode')}) "
            f"sdk {got.get('minSdk')}/{got.get('targetSdk')} "
            f"icon={got.get('icon')} {got.get('elapsedMs')}ms"
        )
        for d in diffs:
            print(f"       {d}")
        if diffs:
            failures += 1

    print(f"\n{len(args.apks) - failures}/{len(args.apks)} packages matched")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
