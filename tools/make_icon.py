"""Generate ScreenHider's app icon: an 'eye-off' (hidden) glyph on a violet
gradient rounded square. Renders at 4x supersample for clean anti-aliasing,
then writes a multi-resolution .ico."""
from PIL import Image, ImageDraw

SS = 1024                      # master render size
def lerp(a, b, t): return tuple(int(a[i] + (b[i]-a[i])*t) for i in range(3))

TOP = (124, 58, 237)           # violet-600  #7C3AEA
BOT = (79, 70, 229)            # indigo-600  #4F46E5
WHITE = (255, 255, 255, 255)

img = Image.new("RGBA", (SS, SS), (0, 0, 0, 0))
draw = ImageDraw.Draw(img)

# --- gradient background (vertical) on a rounded-square mask ---
grad = Image.new("RGBA", (SS, SS))
gd = ImageDraw.Draw(grad)
for y in range(SS):
    gd.line([(0, y), (SS, y)], fill=lerp(TOP, BOT, y / SS) + (255,))
mask = Image.new("L", (SS, SS), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, SS-1, SS-1], radius=int(SS*0.22), fill=255)
img.paste(grad, (0, 0), mask)

cx, cy = SS//2, SS//2
from PIL import ImageChops

def lens_mask(hw, hh):
    """Smooth pointed-lens (eye) shape as the intersection of two big disks."""
    d = (hw*hw - hh*hh) / (2*hh)     # disk centre offset from the mid-line
    R = d + hh                       # disk radius
    up = Image.new("L", (SS, SS), 0)
    ImageDraw.Draw(up).ellipse([cx-R, cy+d-R, cx+R, cy+d+R], fill=255)  # bulges up
    dn = Image.new("L", (SS, SS), 0)
    ImageDraw.Draw(dn).ellipse([cx-R, cy-d-R, cx+R, cy-d+R], fill=255)  # bulges down
    return ImageChops.darker(up, dn)  # intersection = lens

# --- eye outline: outer lens minus inner lens => an even ring ---
STROKE = 50
outer = lens_mask(340, 200)
inner = lens_mask(340 - STROKE, 200 - STROKE)
ring  = ImageChops.subtract(outer, inner)
white = Image.new("RGBA", (SS, SS), WHITE)
img.paste(white, (0, 0), ring)

# --- iris ---
ir = 104
draw = ImageDraw.Draw(img)
draw.ellipse([cx-ir, cy-ir, cx+ir, cy+ir], fill=WHITE)

# --- diagonal slash with a clean gap (the 'off' part) ---
p1, p2 = (cx-300, cy-300), (cx+300, cy+300)
gap = Image.new("L", (SS, SS), 0)
ImageDraw.Draw(gap).line([p1, p2], fill=255, width=150)
img.paste(grad, (0, 0), gap)                # restore background inside the gap band
draw = ImageDraw.Draw(img)
draw.line([p1, p2], fill=WHITE, width=58)

# --- write multi-resolution .ico (encoder downsamples from the 256px master) ---
sizes = [16, 24, 32, 48, 64, 128, 256]
master = img.resize((256, 256), Image.LANCZOS)
master.save("src/icon.ico", format="ICO", sizes=[(s, s) for s in sizes])
master.save("tools/icon_preview.png")     # for visual check
print("wrote src/icon.ico with sizes", sizes)
