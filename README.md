&lt;h1 align=&quot;center&quot;&gt;⚡ Picom Vulkan Backend (&lt;code&gt;next&lt;/code&gt; / v13)&lt;/h1&gt;

&lt;p align=&quot;center&quot;&gt;
  A lightweight, custom Vulkan compositor backend for &lt;code&gt;picom&lt;/code&gt;, optimized for tile-based mobile GPUs (Adreno / Turnip) and rootless X11 environments (Termux:X11) without DMA-BUF.
&lt;/p&gt;

&lt;p align=&quot;center&quot;&gt;
  &lt;strong&gt;🇬🇧 English&lt;/strong&gt; &amp;nbsp;|&amp;nbsp; &lt;a href=&quot;README.fa.md&quot;&gt;&lt;strong&gt;🇮🇷 فارسی&lt;/strong&gt;&lt;/a&gt;
&lt;/p&gt;

---

## 🚀 Overview

This fork adds a native **Vulkan** backend (`--backend vulkan`) to [`yshui/picom`](https://github.com/yshui/picom) (`next` branch / Backend API 2.0).  
It is engineered specifically for **rootless environments without `/dev/dri` or DMA-BUF** (such as native `glibc` inside Termux + Termux:X11 on Android), focusing on ultra-low input latency, minimal CPU/memory bandwidth, and smooth window animations on Qualcomm **Adreno 610 (Mesa Turnip)**.

---

## ✨ Key Features & Optimizations

- 🖼️ **Rootless X11 Pixmap Capture (`MIT-SHM` + Fallback):**
  - Captures window pixmaps via `xcb_shm_get_image` (`xcb-shm`) with automatic fallback to `xcb_get_image` — no kernel DRM/DMA-BUF required.
- 🎯 **Dirty Sub-Rectangle Sync (`invalidate_image`):**
  - Hooked `ev_damage_notify` in `src/event.c` to notify the Vulkan backend of exact damaged bounding boxes (`dirty_x1..dirty_y2`).
  - Static windows (desktop, panels, background apps) are **never** re-fetched or re-uploaded during animations.
- 🧩 **Adreno GMEM-Friendly Batched RenderPass:**
  - Consecutive `vk_blit` and `vk_apply_alpha` calls targeting the same image stay inside a single `VkRenderPass`, avoiding expensive tile-memory (GMEM) flushes and DDR reloads between windows.
- ⚡ **Fast-Path Branchless Shader & Opaque Bypass:**
  - Minimal `vk_blit_fast.frag` shader with zero branches, precomputed `inv_tex_size`, and no extra mask/border fetches for standard windows.
  - Disables hardware blending (`blendEnable = VK_FALSE`) on opaque 24-bit X11 pixmaps (`alpha = 1.0`), cutting GMEM bandwidth roughly in half.
  - Uses `VK_FILTER_NEAREST` for crisp `1:1` unscaled windows (1 texel fetch/pixel) and switches to `VK_FILTER_LINEAR` only during zoom animations.
- 🔄 **Double-Buffered Frames & Zero-Stall Cleanup:**
  - `VK_MAX_FRAMES_IN_FLIGHT = 2` with per-frame command/descriptor pools, dynamic VBO/IBO, and a bump-allocated per-frame staging buffer.
  - Deferred GPU resource destruction queued per frame after fence completion (eliminating `vkDeviceWaitIdle` stutters).
- 💪 **ARM64 NEON Pixel Conversion:**
  - 64-byte unrolled `aarch64` NEON loop (`copy_bgra_pixels`) with prefetching to force `0xFF` alpha on 24-bit XRGB pixmaps.
- 📊 **Accurate Damage Tracking (`buffer_age`):**
  - Tracks per-swapchain-image ages so `use-damage = true` only composites and copies changed screen regions.
- 🛠️ **SPIR-V Build Integration:**
  - `src/backend/vulkan/spv2c.py` compiles GLSL shaders into C headers at build time via `glslc` or `glslangValidator`.

---

## ⚠️ Current Scope & Limitations

- Built for **smooth, low-latency window animations** (`appear`, `disappear`, `fly-in`/`fly-out`, `slide-in`/`slide-out`) and responsive mouse/touch input.
- **Blur is currently stubbed out** (`BACKEND_QUIRK_SLOW_BLUR`) to keep GPU load minimal on mobile hardware.

---

## 📱 Tested Hardware & Environment

- **Device:** Xiaomi Redmi Note 13 4G
- **SoC / GPU:** Qualcomm Snapdragon 685 — Adreno (TM) 610
- **Vulkan Driver:** Mesa Turnip (via `/dev/kgsl-3d0`)
- **OS & Stack:** Android 15 (HyperOS) · Rootless Termux + native `glibc` · Termux:X11 · XFCE4 (`WhiteSur-Light`)

---

## 🔧 Building

### Dependencies
- Standard `picom` build deps (`meson`, `ninja`, `gcc`/`clang`, `libxcb`, `pixman`, `libev`, `uthash`, `libconfig`, etc.)
- `vulkan-headers`, `vulkan-loader`, `xcb-shm` (`libxcb-shm-dev`)
- `glslc` (`shaderc`) or `glslangValidator`

### Standard Linux
```bash
meson setup build-vk --buildtype=release -Dvulkan=true
ninja -C build-vk
```

### Termux `glibc` Environment
```bash
meson setup build-vk-rel --buildtype=release -Dvulkan=true
ninja -C build-vk-rel
patchelf --set-interpreter "$GLIBC/lib/ld-linux-aarch64.so.1" \
         --set-rpath "$GLIBC/lib:$GLIBC/lib64" \
         ./build-vk-rel/src/picom
```

---

## ⚙️ Recommended Lightweight Config (`picom.conf`)

```ini
backend = "vulkan";
vsync = false;
use-damage = true;
shadow = false;
fading = false;
blur-method = "none";
unredir-if-possible = true;
detect-rounded-corners = false;
detect-client-opacity = false;
xrender-sync-fence = false;

animations = (
  { triggers = [ "open" ]; preset = "appear"; duration = 0.18; scale = 0.88; },
  { triggers = [ "show" ]; preset = "appear"; duration = 0.22; scale = 0.75; },
  { triggers = [ "close" ]; preset = "disappear"; duration = 0.16; scale = 0.86; },
  { triggers = [ "hide" ]; preset = "disappear"; duration = 0.24; scale = 0.68; }
);
```

---

## 🙏 Acknowledgments

- Special thanks to **ChatGPT** for assistance and ideas along the way.
- Extra special thanks to **Gemini Hydrogen** for all the coding, architecture, debugging, and Vulkan/Adreno optimization work.
