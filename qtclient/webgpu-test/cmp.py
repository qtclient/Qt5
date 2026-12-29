"""Compares the pictures of run.sh with WebGL's in Chrome; exit code 1 when one is missing or too different."""
import sys
import numpy as np
from PIL import Image

W, H = 640, 480
def load(tag):
    try:
        data = np.fromfile(f'out/window.{W}x{H}.{tag}', np.uint8)
    except FileNotFoundError:
        return None
    return data.reshape(H, W, 4).astype(int) if data.size == W * H * 4 else None

reference = load('opengl-chrome')
if reference is None or reference.std() < 10:
    sys.exit('opengl-chrome: no picture')
print('opengl-chrome mean %.1f std %.1f' % (reference.mean(), reference.std()))
bad = False
for tag, limit in [('webgpu-chrome', 0.5), ('webgpu-safari', 0.5), ('opengl-safari', 2)]:
    picture = load(tag)
    if picture is None:
        print(tag, 'NO PICTURE'); bad = True; continue
    share = (np.abs(picture - reference).max(2) > 2).mean() * 100
    print('%s: %.2f %% of pixels differ' % (tag, share))
    bad |= share > limit
    Image.fromarray(picture[:, :, :3].astype(np.uint8)).save(f'out/{tag}.png')
Image.fromarray(reference[:, :, :3].astype(np.uint8)).save('out/opengl-chrome.png')
sys.exit(1 if bad else 0)
