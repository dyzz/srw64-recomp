#!/usr/bin/env python3
"""The Switch's loading screen (src/host/switch/switch_platform.cpp, the boot splash), made when
the folder is staged (package.py): per language a 1280 x 720 picture, the Steam art's navy with
its diagonal lines and the language's logo, and per start step a strip with what is loading,
drawn under the logo while the game starts (the console picks the game's language):

  splash/base-<locale>.png       RGB, 1280 x 720
  splash/step-<locale>-<n>.png   RGBA, 1280 x 64, white text centred
  splash/step-<locale>-mods.png  the same, while MOD packages unpack

The console reads them before the game's window exists and blits them into its framebuffer.

  tools/release/switch/splash.py OUT_DIR        (package.py calls make())
"""
from __future__ import annotations

import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[3]
ART = ROOT / 'tools/release/linux/steam-art'
WIDTH, HEIGHT = 1280, 720
# What app::boot_step names on the Switch, in order (the first launch's import, console_data.cpp;
# then every launch's, run_prepared and host.cpp), and what the
# screen says meanwhile.
STEPS = {
    'zh-Hans': ['首次启动：正在检查 ROM（约需半分钟）', '首次启动：正在从 ROM 导入文字与图片', '首次启动：正在整理剧情文本',
                '正在启动', '正在载入剧情与文本', '正在准备画面', '正在准备界面', '正在启动游戏'],
    'zh-Hant': ['首次啟動：正在檢查 ROM（約需半分鐘）', '首次啟動：正在從 ROM 匯入文字與圖片', '首次啟動：正在整理劇情文字',
                '正在啟動', '正在載入劇情與文字', '正在準備畫面', '正在準備介面', '正在啟動遊戲'],
    'ja': ['初回起動：ROM を確認しています（30 秒ほどかかります）', '初回起動：ROM から文字と画像を読み込んでいます',
           '初回起動：シナリオのテキストを整理しています', '起動しています', 'シナリオとテキストを読み込んでいます', '画面を準備しています', 'インターフェースを準備しています', 'ゲームを起動しています'],
    'en': ['First launch: checking the ROM (about half a minute)', 'First launch: importing text and pictures from the ROM',
           'First launch: arranging the story text', 'Starting', 'Loading the story and text', 'Preparing the screens', 'Preparing the interface', 'Starting the game'],
    'ko': ['첫 실행: ROM 확인 중(약 30초 소요)', '첫 실행: ROM에서 텍스트와 이미지 가져오는 중', '첫 실행: 스토리 텍스트 정리 중',
           '시작하는 중', '스토리와 텍스트 불러오는 중', '화면 준비 중', '인터페이스 준비 중', '게임 시작 중'],
}
# While packages placed in mods/ as files unpack (step-<locale>-mods.png, the bar filled by
# their bytes): a voice package of thousands of files takes minutes on an SD card.
MODS = {
    'zh-Hans': '正在安装新放入的 MOD（语音包可能需要几分钟）',
    'zh-Hant': '正在安裝新放入的 MOD（語音包可能需要幾分鐘）',
    'ja': '新しい MOD をインストールしています（ボイスは数分かかることがあります）',
    'en': 'Installing new MODs (a voice pack can take a few minutes)',
    'ko': '새 MOD 설치 중(음성 팩은 몇 분 걸릴 수 있음)',
}
# Each language's face for the strip (Hangul from Droid Sans Fallback, as in the game).
FONTS = {'zh-Hant': 'HarmonyOS_Sans_TC.ttf', 'ja': 'SRW64SansJP.ttf', 'ko': 'DroidSansFallback.ttf'}
# A language without its own wordmark shows the one it stands on (Korean on English,
# docs/design/korean.md): steam_art.py draws en, ja, zh-Hans and zh-Hant only.
LOGO_FALLBACK = {'ko': 'en'}


def base(locale: str) -> Image.Image:
    """The navy of the Steam hero, darker on the left, with its faint diagonals; the language's
    logo above the middle."""
    picture = Image.new('RGB', (WIDTH, HEIGHT))
    pixels = picture.load()
    left, right = (10, 14, 34), (30, 86, 160)
    for x in range(WIDTH):
        for y in range(HEIGHT):
            t = min(1.0, max(0.0, x / WIDTH * 0.85 + (1 - y / HEIGHT) * 0.15))
            pixels[x, y] = tuple(int(a + (b - a) * t) for a, b in zip(left, right))
    lines = Image.new('RGBA', (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(lines)
    for x in range(-HEIGHT, WIDTH + HEIGHT, 170):
        draw.line([(x, HEIGHT), (x + HEIGHT * 0.45, 0)], fill=(255, 255, 255, 22), width=2)
    picture = Image.alpha_composite(picture.convert('RGBA'), lines)
    logo = Image.open(ART / f'logo-{LOGO_FALLBACK.get(locale, locale)}.png').convert('RGBA')
    width = 820
    logo = logo.resize((width, round(logo.height * width / logo.width)), Image.LANCZOS)
    picture.alpha_composite(logo, ((WIDTH - logo.width) // 2, 300 - logo.height // 2))
    return picture.convert('RGB')


def strip(text: str, font: ImageFont.FreeTypeFont) -> Image.Image:
    picture = Image.new('RGBA', (WIDTH, 64), (0, 0, 0, 0))
    draw = ImageDraw.Draw(picture)
    box = draw.textbbox((0, 0), text, font=font)
    x = (WIDTH - (box[2] - box[0])) // 2 - box[0]
    y = (64 - (box[3] - box[1])) // 2 - box[1]
    draw.text((x + 2, y + 2), text, font=font, fill=(0, 0, 0, 140))
    draw.text((x, y), text, font=font, fill=(235, 240, 250, 255))
    return picture


def make(out: Path, fonts: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    for locale, steps in STEPS.items():
        font = ImageFont.truetype(str(fonts / FONTS.get(locale, 'HarmonyOS_Sans_SC.ttf')), 30)
        base(locale).save(out / f'base-{locale}.png', optimize=True)
        for n, text in enumerate(steps):
            strip(text, font).save(out / f'step-{locale}-{n}.png', optimize=True)
        strip(MODS[locale], font).save(out / f'step-{locale}-mods.png', optimize=True)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    make(Path(sys.argv[1]), ROOT / 'build/fonts')
