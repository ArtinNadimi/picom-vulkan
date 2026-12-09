&lt;div align=&quot;center&quot;&gt;

# Picom Vulkan Backend (`next` / v13)

**A lightweight, custom Vulkan compositor backend for `picom`, optimized for tile-based mobile GPUs (Adreno / Turnip) and rootless X11 environments (Termux:X11) without DMA-BUF.**

&lt;p&gt;
  &lt;a href=&quot;#english&quot;&gt;English&lt;/a&gt; | &lt;a href=&quot;#persian&quot;&gt;فارسی&lt;/a&gt;
&lt;/p&gt;

&lt;/div&gt;

---

&lt;a id=&quot;english&quot;&gt;&lt;/a&gt;

## English

### Overview

This fork adds a native **Vulkan** backend (`--backend vulkan`) to [`yshui/picom`](https://github.com/yshui/picom) (`next` branch / Backend API 2.0).  
It is specifically engineered to run smoothly in **rootless environments without `/dev/dri` or DMA-BUF** (such as native `glibc` inside Termux + Termux:X11 on Android), while minimizing CPU overhead, memory bandwidth, and GPU load on mobile tile-based GPUs like Qualcomm **Adreno 610 (Mesa Turnip)**.

### Key Features & Optimizations

- **Rootless X11 Pixmap Capture (`MIT-SHM` + Fallback):**
  - Captures window pixmaps via `xcb_shm_get_image` (`xcb-shm`), with automatic fallback to `xcb_get_image`.
  - No kernel DRM/DRI device nodes or DMA-BUF required.
- **Dirty Sub-Rectangle Sync (`invalidate_image`):**
  - Hooked `ev_damage_notify` in `src/event.c` to notify the Vulkan backend of exact damaged bounding boxes (`dirty_x1..dirty_y2`).
  - Static windows (desktop, panels, background apps) are **never** re-fetched or re-uploaded during animations.
- **Adreno GMEM-Friendly Batched RenderPass:**
  - Consecutive `vk_blit` and `vk_apply_alpha` calls targeting the same image stay inside a single Vulkan `VkRenderPass`, avoiding expensive tile-memory (GMEM) flushes and DDR reloads between windows.
- **Fast-Path Branchless Shader & Opaque Bypass:**
  - Dedicated minimal fragment shader (`vk_blit_fast.frag`) with zero branches, precomputed `inv_tex_size`, and no extra mask/border texture fetches for standard windows.
  - Automatically disables hardware blending (`blendEnable = VK_FALSE`) on opaque 24-bit X11 pixmaps (`alpha = 1.0`), cutting GMEM bandwidth roughly in half.
  - Uses `VK_FILTER_NEAREST` for crisp `1:1` unscaled windows (1 texel fetch per pixel) and switches to `VK_FILTER_LINEAR` only during zoom/scale animations.
- **Double-Buffered Frames-in-Flight & Zero-Stall Cleanup:**
  - `VK_MAX_FRAMES_IN_FLIGHT = 2` with per-frame command pools, descriptor pools, dynamic VBO/IBO, and a bump-allocated per-frame staging buffer.
  - Deferred GPU resource destruction queued per frame after fence completion (eliminating `vkDeviceWaitIdle` input/animation stutters).
- **ARM64 NEON Pixel Conversion:**
  - 64-byte unrolled `aarch64` NEON loop (`copy_bgra_pixels`) with prefetching to force `0xFF` alpha on 24-bit XRGB pixmaps.
- **Accurate Damage Tracking (`buffer_age`):**
  - Tracks per-swapchain-image ages so `use-damage = true` only composites and copies changed screen regions.
- **SPIR-V Build Integration:**
  - `src/backend/vulkan/spv2c.py` compiles GLSL shaders into C headers at build time via `glslc` or `glslangValidator`.

### Current Scope & Limitations

- Built primarily for **smooth, low-latency window animations** (`appear`, `disappear`, `fly-in`/`fly-out`, `slide-in`/`slide-out`) and low input lag.
- **Blur is currently stubbed out** (`BACKEND_QUIRK_SLOW_BLUR`) to keep GPU usage minimal on mobile hardware.

### Tested Hardware & Environment

- **Device:** Xiaomi Redmi Note 13 4G
- **SoC / GPU:** Qualcomm Snapdragon 685 — Adreno (TM) 610
- **Vulkan Driver:** Mesa Turnip (via `/dev/kgsl-3d0`)
- **OS & Stack:** Android 15 (HyperOS) · Rootless Termux + native `glibc` environment · Termux:X11 · XFCE4 (`WhiteSur-Light`)

### Building

#### Dependencies
- Standard `picom` build dependencies (`meson`, `ninja`, `gcc`/`clang`, `libxcb`, `pixman`, `libev`, `uthash`, `libconfig`, etc.)
- Vulkan headers & loader (`vulkan-headers`, `vulkan-loader`)
- `xcb-shm` (`libxcb-shm-dev`)
- `glslc` (from `shaderc`) or `glslangValidator`

#### Standard Linux
```bash
meson setup build-vk --buildtype=release -Dvulkan=true
ninja -C build-vk
```

#### Termux `glibc` Environment
```bash
meson setup build-vk-rel --buildtype=release -Dvulkan=true
ninja -C build-vk-rel
patchelf --set-interpreter "$GLIBC/lib/ld-linux-aarch64.so.1" \
         --set-rpath "$GLIBC/lib:$GLIBC/lib64" \
         ./build-vk-rel/src/picom
```

### Recommended Lightweight Config (`picom.conf`)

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

### Acknowledgments

- Special thanks to **ChatGPT** for assistance and ideas along the way.
- Extra special thanks to **Gemini Hydrogen** for all the coding, architecture, debugging, and Vulkan/Adreno optimization work.

---

&lt;a id=&quot;persian&quot;&gt;&lt;/a&gt;
&lt;div dir=&quot;rtl&quot;&gt;

## فارسی

### معرفی پروژه

این مخزن یک فورک از [`yshui/picom`](https://github.com/yshui/picom) (شاخه `next` / Backend API 2.0) است که یک **بک‌اند اختصاصی Vulkan** (`--backend vulkan`) به آن اضافه شده است.  
هدف اصلی این پروژه اجرای کاملاً روان و سبک کامپوزیتور با انیمیشن پنجره‌ها در **محیط‌های بدون روت و بدون `/dev/dri` یا DMA-BUF** (مانند محیط `glibc` در Termux + Termux:X11 روی اندروید) با کمترین فشار ممکن روی پردازنده‌های گرافیکی موبایل مثل **Adreno 610 (درایور Mesa Turnip)** است.

### ویژگی‌ها و بهینه‌سازی‌های انجام‌شده

- **کپچر پیکس‌مپ X11 بدون نیاز به روت (`MIT-SHM`):**
  - دریافت تصویر پنجره‌ها از طریق `xcb_shm_get_image` (`xcb-shm`) و پشتیبانی از `xcb_get_image` به‌عنوان مسیر جایگزین، بدون نیاز به DMA-BUF یا دسترسی کرنل.
- **سینک ناحیه‌ای تغییرات (`invalidate_image`):**
  - اتصال رویداد `ev_damage_notify` در `src/event.c` به بک‌اند ولکان تا فقط مستطیلِ آسیب‌دیده (`dirty_x1..dirty_y2`) از X11 منتقل شود.
  - پنجره‌های ثابت (پس‌زمینه، پنل و برنامه‌های بدون تغییر) حین انیمیشن به‌هیچ‌وجه دوباره کپی یا آپلود نمی‌شوند.
- **RenderPass دسته‌ای (Batched RenderPass) سازگار با GMEM آدرنو:**
  - دستورات متوالی رسم پنجره‌ها روی یک هدف در یک `VkRenderPass` واحد تجمیع می‌شوند تا از تخلیه و بارگذاری مکرر حافظه کاشی (GMEM) تراشه Adreno 610 جلوگیری شود.
- **شیدر مسیر سریع بدون انشعاب و حذف Blend برای پنجره‌های مات:**
  - شیدر سبک `vk_blit_fast.frag` بدون دستور شرطی (`if`)، بدون فراخوانی `textureSize()` در هر پیکسل و بدون نمونه‌برداری اضافه از ماسک.
  - خاموش شدن خودکار `blendEnable` برای پنجره‌های مات ۲۴ بیتی (`alpha = 1.0`) که پهنای‌باند خواندن از GMEM را تقریباً نصف می‌کند.
  - استفاده از `VK_FILTER_NEAREST` در مقیاس ۱:۱ (۱ تکسل برای هر پیکسل) و سوییچ خودکار به `VK_FILTER_LINEAR` فقط هنگام انیمیشن زوم.
- **Double-Buffering فریم‌ها و آزادسازی تاخیری منابع:**
  - استفاده از ۲ فریم هم‌زمان (`VK_MAX_FRAMES_IN_FLIGHT = 2`) با بافرهای مجزای `VBO/IBO/Staging` در هر فریم و آزادسازی بدون توقف منابع پس از اتمام Fence (حذف کامل لگ ناشی از `vkDeviceWaitIdle`).
- **تبدیل پیکسلی ARM64 NEON:**
  - کپی ۶۴ بایتی بازشده (Unrolled) با دستورالعمل‌های NEON برای ست کردن کانال آلفای `0xFF` در پیکس‌مپ‌های ۲۴ بیتی.
- **پشتیبانی واقعی از `buffer_age` و `use-damage`:**
  - ردیابی سن هر تصویر Swapchain تا فقط بخش‌های تغییریافته صفحه دوباره رسم و کپی شوند.
- **کامپایل خودکار شیدرها به SPIR-V:**
  - تبدیل شیدرهای GLSL به هدر C در زمان بیلد از طریق `spv2c.py` با `glslc` یا `glslangValidator`.

### محدودیت‌های فعلی

- تمرکز این نسخه روی **روانی انیمیشن پنجره‌ها، مصرف ناچیز GPU و حداقل تاخیر ورودی (موس و لمس)** است.
- قابلیت **Blur فعلاً غیرفعال/استاب شده است** (`BACKEND_QUIRK_SLOW_BLUR`) تا به GPU موبایل فشار اضافی وارد نشود.

### مشخصات دستگاه مورد تست

- **مدل گوشی:** Xiaomi Redmi Note 13 4G
- **تراشه و پردازنده گرافیکی:** Qualcomm Snapdragon 685 — Adreno (TM) 610
- **درایور ولکان:** Mesa Turnip (از طریق `/dev/kgsl-3d0`)
- **سیستم‌عامل و محیط:** Android 15 (HyperOS) · محیط بومی `glibc` در Termux بدون روت · Termux:X11 · دسکتاپ XFCE4 (تم `WhiteSur-Light`)

### راهنمای بیلد و اجرا

#### بیلد در محیط Termux `glibc`
```bash
meson setup build-vk-rel --buildtype=release -Dvulkan=true
ninja -C build-vk-rel
patchelf --set-interpreter "$GLIBC/lib/ld-linux-aarch64.so.1" \
         --set-rpath "$GLIBC/lib:$GLIBC/lib64" \
         ./build-vk-rel/src/picom
```

### قدردانی و تشکر

- تشکر ویژه از **ChatGPT** بابت همراهی و ایده‌ها در طول مسیر.
- و تشکر **فوق‌ویژه از Gemini Hydrogen** بابت تمام کدنویسی، طراحی معماری، دیباگ و بهینه‌سازی‌های بک‌اند ولکان.

&lt;/div&gt;
