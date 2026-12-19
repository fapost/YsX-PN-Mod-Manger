import argparse
import os
import zipfile

parser = argparse.ArgumentParser(description="Package YsX PN Mod Manager release ZIP without zh_cn.")
parser.add_argument("--game-dir", default=os.environ.get("YSX_GAME_DIR", ""), help="Path to Ys X: Proud Nordics root directory")
parser.add_argument("--out-dir", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "release"), help="Output directory for release ZIP")
args = parser.parse_args()

if not args.game_dir:
    raise SystemExit("Please pass --game-dir <path> or set YSX_GAME_DIR.")

GAME_ROOT = os.path.abspath(args.game_dir)
MOD_ROOT = os.path.join(GAME_ROOT, "YsX PN Mod")
RELEASE_DIR = os.path.abspath(args.out_dir)
OUT_ZIP = os.path.join(RELEASE_DIR, "YsX_PN_Mod_Manager_v1.0.zip")

# Release ZIP excludes zh_cn localization mod and disables optional plugins by default
EXCLUDED_MODS = {"zh_cn"}
DEFAULT_MODS_CFG = (
    "# Ys X Proud Nordics MOD Manager config (1=enabled, 0=disabled)\r\n"
    "dana_karja=0\r\n"
    "exp_hud=0\r\n"
    "one_hit_999999=0\r\n"
)
README_TXT = (
    "=== YsX PN Mod Manager v1.0 (无汉化版) ===\r\n"
    "\r\n"
    "安装方法：\r\n"
    "1. 关闭游戏，将压缩包内的 winmm.dll 和 \"YsX PN Mod\" 文件夹解压到游戏根目录（与 ysx_pn.exe 同级）。\r\n"
    "2. 启动游戏后按 F8 打开/收起 MOD 管理器（默认全部关闭，可按需开启）。\r\n"
    "3. 卸载时只需删除游戏根目录下的 winmm.dll 和 \"YsX PN Mod\" 文件夹，不修改任何原版文件。\r\n"
    "\r\n"
    "内置示例 MOD（默认关闭）：\r\n"
    "- dana_karja      ：丹娜替换卡嘉模型（含 plugin.dll 与运行时挂点偏移）\r\n"
    "- exp_hud         ：实时经验显示插件（AddExp Hook）\r\n"
    "- one_hit_999999  ：一刀999999（支持 F8 实时热开关）\r\n"
    "\r\n"
    "说明：本发布包不包含任何汉化包（zh_cn），如需挂载汉化或其他 MOD，放入 \"YsX PN Mod\\mods\\<mod_id>\\\" 即可。\r\n"
)


def main() -> None:
    os.makedirs(RELEASE_DIR, exist_ok=True)
    winmm_path = os.path.join(GAME_ROOT, "winmm.dll")
    mods_dir = os.path.join(MOD_ROOT, "mods")

    if not os.path.isfile(winmm_path):
        raise FileNotFoundError(f"Missing {winmm_path}")
    if not os.path.isdir(mods_dir):
        raise FileNotFoundError(f"Missing {mods_dir}")

    file_count = 0
    with zipfile.ZipFile(OUT_ZIP, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.write(winmm_path, "winmm.dll")
        file_count += 1

        zf.writestr("YsX PN Mod/mods.cfg", DEFAULT_MODS_CFG.encode("utf-8"))
        zf.writestr("YsX PN Mod/README_使用说明.txt", README_TXT.encode("utf-8"))
        file_count += 2

        for name in sorted(os.listdir(mods_dir)):
            if name.lower() in EXCLUDED_MODS:
                continue
            mod_path = os.path.join(mods_dir, name)
            if not os.path.isdir(mod_path):
                continue
            for root, _, files in os.walk(mod_path):
                for fn in sorted(files):
                    full = os.path.join(root, fn)
                    rel = os.path.relpath(full, GAME_ROOT).replace("\\", "/")
                    zf.write(full, rel)
                    file_count += 1

    size_mb = os.path.getsize(OUT_ZIP) / (1024 * 1024)
    print(f"[OK] Packed {OUT_ZIP}")
    print(f"     Files: {file_count} | Size: {size_mb:.2f} MB")
    print("     Excluded: zh_cn/, logs/, local mods.cfg")
    print("     Default mods.cfg: dana_karja=0, one_hit_999999=0")


if __name__ == "__main__":
    main()
