Linux Snow Custom PNG Assets
============================

Place your transparent PNG files (RGBA with alpha channel) in either:
  1) This `assets/` folder next to the `linux-snow` binary / project root, OR
  2) `~/.config/linux-snow/assets/` (takes highest priority for user overrides)

After adding or replacing PNGs while the app is running, open the tray menu
and click "Reload Custom PNG Assets" (or "Reload PNGs" in Settings).

Expected Filenames & Recommended Dimensions
-------------------------------------------
1. lights.png
   - Purpose: Draped/tiled Christmas lights along any enabled monitor edges.
   - Recommended dimensions: 512x64 px (or 256x48 to 1024x96 px), seamless
     horizontally so it tiles cleanly across any monitor width.
   - Notes: Keep bulbs bright against a transparent background; the twinkle
     shader automatically modulates bulb brightness and halo glow.

2. sleigh.png
   - Purpose: Santa's sleigh sprite (facing right, +X direction).
   - Recommended dimensions: 256x128 px (or ~2:1 aspect ratio, transparent PNG).

3. reindeer.png
   - Purpose: Reindeer sprite/team (facing right, +X direction).
   - Recommended dimensions: 256x128 px (or ~2:1 aspect ratio, transparent PNG).
   - Notes: If both `sleigh.png` and `reindeer.png` are present, they are
     composited together with golden reins. If only one is present, that sprite
     flies across the screen. If neither is present, a clean procedural vector
     sleigh + reindeer silhouette is used automatically.

4. snowflakes.png (or snowflake.png, optional)
   - Purpose: Custom snowflake texture or sprite strip (horizontal `N*H x H` or vertical `W x N*W`).
   - Recommended dimensions:
     - Single flake: 128x128 px (square)
     - Sprite sheet strip: N*128 x 128 px (e.g. 512x128 px for 4 unique flakes,
       or 1024x128 px for 8 flakes; width must be an integer multiple of height).
   - Notes: Draw white/pale-blue flakes on a transparent background. If omitted,
     a crisp procedural GLSL bokeh & 6-fold crystal shader is used automatically.

5. tree.png (optional)
   - Purpose: Small decorative Christmas tree placed above the bottom snowbank.
   - Recommended dimensions: 128x180 px (transparent PNG). If omitted, a
     procedural layered pine tree with twinkling ornaments and star topper is used.
