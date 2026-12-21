"""Side-by-side proof sheets and videos from a folder of <name>_vanilla / <name>_replaced captures.

Usage: python make_sheets.py <folder> [columns]"""
import glob
import os
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont


def font(size):
    try:
        return ImageFont.truetype("arial.ttf", size)
    except OSError:
        return ImageFont.load_default()


def main():
    folder = os.path.abspath(sys.argv[1])
    per_sheet = int(sys.argv[2]) if len(sys.argv) > 2 else 6
    names = sorted(os.path.basename(p)[:-len("_vanilla.png")] for p in glob.glob(os.path.join(folder, "*_vanilla.png")))
    names = [n for n in names if os.path.exists(os.path.join(folder, n + "_replaced.png"))]
    w, h, bar = 640, 360, 34
    for s in range(0, len(names), per_sheet):
        chunk = names[s:s + per_sheet]
        sheet = Image.new("RGB", (w * 2, (h + bar) * len(chunk)), (20, 20, 20))
        d = ImageDraw.Draw(sheet)
        for i, n in enumerate(chunk):
            y = i * (h + bar)
            for j, kind in enumerate(("vanilla", "replaced")):
                im = Image.open(os.path.join(folder, "%s_%s.png" % (n, kind))).convert("RGB").resize((w, h))
                sheet.paste(im, (j * w, y + bar))
                d.text((j * w + 10, y + 6), "%s: %s" % (n, "vanilla" if kind == "vanilla" else "replaced through OAR"),
                       fill=(255, 255, 255) if kind == "vanilla" else (255, 200, 60), font=font(20))
        out = os.path.join(folder, "sheet_%d.png" % (s // per_sheet + 1))
        sheet.save(out)
        print(out)
    for v in sorted(glob.glob(os.path.join(folder, "*_vanilla.mp4"))):
        r = v.replace("_vanilla.mp4", "_replaced.mp4")
        if not os.path.exists(r):
            continue
        out = v.replace("_vanilla.mp4", "_compare.mp4")
        name = os.path.basename(v)[:-len("_vanilla.mp4")]
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", v, "-i", r, "-filter_complex",
                        "[0:v]scale=640:360,drawtext=fontfile='C\\:/Windows/Fonts/arial.ttf':text='%s vanilla':x=10:y=10:fontsize=22:fontcolor=white:box=1:boxcolor=black@0.5[a];"
                        "[1:v]scale=640:360,drawtext=fontfile='C\\:/Windows/Fonts/arial.ttf':text='%s replaced through OAR':x=10:y=10:fontsize=22:fontcolor=yellow:box=1:boxcolor=black@0.5[b];"
                        "[a][b]hstack=inputs=2,format=yuv420p" % (name, name), "-shortest", out], check=False)
        print(out)


if __name__ == "__main__":
    main()
