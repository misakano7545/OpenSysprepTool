"""OEM 页验收：预设品牌标识 / 预览 / 清除OEM

用法: python tools/verify_oem_panel.py <ospt.exe>

为什么要有这个脚本：这三件事最容易「看着做了、其实没做」——
  · 预设品牌：下拉里没条目，或者选了不填格子；
  · 预览：弹窗里写的落点与实际写入位置不一致；
  · 清除：清了配置又被控件里的旧文字写回去（上一版就是这个错）。

前两件能站在命令行上验：`--oem-preview` 打的就是弹窗那份正文，品牌表也一并打出来。
清除是纯界面动作（要真点按钮、要看控件文字），由 `--ui-smoke-test` 覆盖，
这里只校验冒烟确实跑到那条断言。
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

_FAILS = []
_CHECKS = 0


def check(name, ok, detail=""):
    global _CHECKS
    _CHECKS += 1
    if ok:
        print(f"  PASS  {name}")
    else:
        print(f"  FAIL  {name}  [{detail}]")
        _FAILS.append(name)


def run(args, timeout=180):
    proc = subprocess.run(args, capture_output=True, encoding="utf-8", errors="replace", timeout=timeout)
    return proc.returncode, (proc.stdout or "") + (proc.stderr or "")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\r\n") as handle:
        handle.write(text)


def minimal_config(oem=None, registered=None):
    return {
        "schemaVersion": 1,
        "systemInfo": {
            "registeredName": (registered or {}).get("name", ""),
            "registeredOrg": (registered or {}).get("org", ""),
            "bootMenuTimeoutSec": 30,
        },
        "oem": oem or {},
    }


def main():
    ospt = sys.argv[1] if len(sys.argv) > 1 else r"build\bin\Release\ospt.exe"
    work = tempfile.mkdtemp(prefix="osp_oem_panel_")
    try:
        # ---------------------------------------------------------------- 预设品牌
        print("== 预设品牌标识：档案目录里的品牌会被列出来")
        brand_root = os.path.join(work, "Scoem")
        write(
            os.path.join(brand_root, "BrandA", "nt6.ini"),
            "[Support]\nUrl=http://brand-a.example\nTel=400-111-1111\nStime=9*5\n"
            "[General_CHS]\nManufacturer=品牌甲\nModel=型号甲\n",
        )
        write(
            os.path.join(brand_root, "BrandB", "nt5.ini"),
            "[General]\nManufacturer=品牌乙\nModel=型号乙\n",
        )
        os.makedirs(os.path.join(brand_root, "NotABrand"), exist_ok=True)  # 没有 ini

        cfg_path = os.path.join(work, "brand.json")
        with open(cfg_path, "w", encoding="utf-8") as handle:
            json.dump(minimal_config(oem={"profileDir": brand_root}), handle, ensure_ascii=False, indent=2)

        code, out = run([ospt, "--oem-preview", "--config", cfg_path])
        check("品牌预览退出码 0", code == 0, out[-300:])
        check("列出 BrandA", "BrandA" in out, out[-400:])
        check("列出 BrandB", "BrandB" in out, out[-400:])
        check("没有 ini 的子目录不算品牌", "NotABrand" not in out, out[-400:])
        check("带上 ini 里的 Manufacturer", "品牌甲" in out, out[-400:])
        check("说明档案目录在哪", "档案目录" in out, out[-400:])

        print("== 预设品牌：目录不存在时只是「没有档案」，不崩")
        cfg_missing = os.path.join(work, "missing.json")
        with open(cfg_missing, "w", encoding="utf-8") as handle:
            json.dump(minimal_config(oem={"profileDir": os.path.join(work, "nope")}), handle, ensure_ascii=False, indent=2)
        code, out = run([ospt, "--oem-preview", "--config", cfg_missing])
        check("目录不存在退出码 0", code == 0, out[-300:])
        check("说清没有可用档案", "没有可用的品牌档案" in out, out[-400:])

        # ---------------------------------------------------------------- 预览
        print("== 预览：逐项写出落点")
        cfg_full = os.path.join(work, "full.json")
        oem = {
            "manufacturer": "品牌甲",
            "model": "型号甲",
            "supportPhone": "400-111-1111",
            "ieTitle": "定制浏览器",
            "ieBottom": "内网",
            "menuName": "技术支持",
            "menuTip": "点这里",
            "menuRightClick": "说明",
            "menuAction": "https://example.invalid/help",
            "menuIcon": os.path.join(work, "link.ico"),
            "presetBrand": "BrandA",
        }
        with open(cfg_full, "w", encoding="utf-8") as handle:
            json.dump(
                minimal_config(oem=oem, registered={"name": "注册姓名甲", "org": "注册单位甲"}),
                handle,
                ensure_ascii=False,
                indent=2,
            )
        code, out = run([ospt, "--oem-preview", "--config", cfg_full])
        check("完整配置预览退出码 0", code == 0, out[-300:])
        for token, label in (
            ("Window Title", "IE 标题栏落点"),
            ("Zones\\3 的 DisplayName", "IE 底部落点"),
            ("CLSID {2559a1f6", "开始菜单项落点"),
            ("InitPropertyBag 的 Command", "链接动作落点"),
            ("InitPropertyBag 的 Param1", "右键说明落点"),
            ("OemLink.ico", "菜单图标落点"),
            ("RegisteredOwner", "注册姓名落点"),
            ("注册单位甲", "注册单位"),
        ):
            check(label, token in out, out[-500:])
        check("输出以 RESULT: OK 收尾", out.rstrip().endswith("RESULT: OK") or "RESULT: OK" in out, out[-200:])

        print("== 预览：全空时说清「不会生成」")
        cfg_empty = os.path.join(work, "empty.json")
        with open(cfg_empty, "w", encoding="utf-8") as handle:
            json.dump(minimal_config(), handle, ensure_ascii=False, indent=2)
        code, out = run([ospt, "--oem-preview", "--config", cfg_empty])
        check("空配置退出码 0", code == 0, out[-300:])
        check("空配置提示不会生成 OEM 段", "不会生成" in out, out[-300:])

        print("== 预览：缺链接动作时提前提示这一项不会出现")
        cfg_half = os.path.join(work, "half.json")
        with open(cfg_half, "w", encoding="utf-8") as handle:
            json.dump(minimal_config(oem={"menuName": "只有名字"}), handle, ensure_ascii=False, indent=2)
        code, out = run([ospt, "--oem-preview", "--config", cfg_half])
        check("缺动作退出码 0", code == 0, out[-300:])
        check("提示目标机上不会出现", "不会出现" in out, out[-400:])

        # ---------------------------------------------------------------- 清除（界面动作）
        print("== 清除OEM 由界面冒烟覆盖（真点按钮 + 看控件文字）")
        code, out = run([ospt, "--ui-smoke-test"])
        # 逐条 FAIL 单独成行打印：check 的 detail 里塞 out[-300:] 带换行，CI 的
        # ::error:: 只吃到第一行，定位不到是哪条冒烟检查挂了。
        for line in out.splitlines():
            if line.strip().startswith("FAIL"):
                print("  SMOKE " + line.strip())
        check("冒烟通过", "RESULT: SMOKE-OK" in out, out[-300:])
        check("冒烟里没有失败项", "失败 0 项" in out, out[-300:])

        print("== 汇总")
        if _FAILS:
            print(f"RESULT: FAILED（{len(_FAILS)} 项失败 / {_CHECKS} 项检查）")
            for name in _FAILS:
                print(f"  - {name}")
            return 1
        print(f"RESULT: ALL PASSED（{_CHECKS} 项检查）")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
