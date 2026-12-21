"""Generate the private build's hbmenu icon and loading art. Needs Pillow."""
import argparse
import gzip
import hashlib
from pathlib import Path
from urllib.request import urlopen
from PIL import Image, ImageDraw, ImageFont

root = Path(__file__).resolve().parents[3]
out = root / 'build/switch-runtime/branding'
out.mkdir(exist_ok=True, parents=True)
args = argparse.ArgumentParser()
args.add_argument('--font', type=Path, default=root / 'assets/fonts/LiberationSerif-Bold.ttf')
args.add_argument('--export-loading', type=Path, help='Export just the Loading mask with --font and exit')
args = args.parse_args()
loading_size = (128, 48)
if args.export_loading:
    mask = Image.new('L', loading_size)
    font = ImageFont.truetype(str(args.font), 23, layout_engine=ImageFont.Layout.BASIC)
    ImageDraw.Draw(mask).text((64, 24), 'Loading', anchor='mm', font=font, fill=255)
    args.export_loading.write_bytes(gzip.compress(mask.tobytes(), mtime=0))
    raise SystemExit(0)

original = out / 'original.png'
data = original.read_bytes() if original.exists() else urlopen(
    'https://raw.githubusercontent.com/MobCat/MobCats-original-xbox-game-list/main/icon/5443/5443000D.png',
    timeout=20).read()
if hashlib.sha256(data).hexdigest() != 'cdabace4b7202a9bdcde7ad07b651c08ecf53d81649ede6c24ce1f0f0cb0261d':
    raise ValueError('Unexpected original Xbox icon')
original.write_bytes(data)
art = Image.open(original).convert('RGBA')
bg = '#101014'
# Original Xbox tile stays on the splash; hbmenu uses the official square cover.
cover = out / 'ngb-color.jpg'
color = cover.read_bytes() if cover.exists() else urlopen(
    'https://store-images.s-microsoft.com/image/apps.57582.65292684070648119.ad98b5eb-291c-4d54-bdba-448d32cc1331.48c22332-80c6-452e-8806-610a9c588d93?w=256&h=256&format=jpg',
    timeout=20).read()
if hashlib.sha256(color).hexdigest() != '0dcaae7cf77faba8026f846cee0af5204fd01479502f7a01e95984c063cb1fcb':
    raise ValueError('Unexpected Xbox store cover')
cover.write_bytes(color)
(out / 'ngb-icon.jpg').write_bytes(color)
canvas = Image.new('RGB', (1280, 720), bg)
tile = art.resize((176, 176), Image.Resampling.LANCZOS)
canvas.paste(tile, (552, 165), tile)
draw = ImageDraw.Draw(canvas)
# Use the same letter spacing whether or not Pillow was built with libraqm.
title = ImageFont.truetype(str(args.font), 44, layout_engine=ImageFont.Layout.BASIC)
draw.text((640, 406), 'NINJA GAIDEN BLACK', anchor='mm', font=title, fill='#f4f1ed')
# Keep the original sans-serif Loading caption without requiring Arial on the host.
coverage = gzip.decompress(Path(__file__).with_name('loading-caption.gz').read_bytes())
if len(coverage) != loading_size[0] * loading_size[1]:
    raise ValueError('Invalid Loading caption data')
mask = Image.frombytes('L', loading_size, coverage)
canvas.paste('#c7c3c2', (576, 492, 704, 540), mask)
draw.rounded_rectangle((608,454,672,457),radius=1,fill='#b33134')
canvas.save(out / 'loading-preview.png')
(out / 'loading.rgba').write_bytes(canvas.resize((640,360),Image.Resampling.LANCZOS).convert('RGBA').tobytes())
