&lt;h1 align=&quot;center&quot;&gt;⚡ بک‌اند ولکان برای Picom (نسخه &lt;code&gt;next&lt;/code&gt; / v13)&lt;/h1&gt;

&lt;p align=&quot;center&quot;&gt;
  بک‌اند سبک و اختصاصی Vulkan برای کامپوزیتور &lt;code&gt;picom&lt;/code&gt;، بهینه‌شده برای پردازنده‌های گرافیکی موبایل (Adreno / Turnip) و محیط‌های X11 بدون روت (Termux:X11) بدون نیاز به DMA-BUF.
&lt;/p&gt;

&lt;p align=&quot;center&quot;&gt;
  &lt;a href=&quot;README.md&quot;&gt;&lt;strong&gt;🇬🇧 English&lt;/strong&gt;&lt;/a&gt; &amp;nbsp;|&amp;nbsp; &lt;strong&gt;🇮🇷 فارسی&lt;/strong&gt;
&lt;/p&gt;

---

&lt;div dir=&quot;rtl&quot;&gt;

## 🚀 معرفی پروژه

این مخزن یک فورک از [`yshui/picom`](https://github.com/yshui/picom) (شاخه `next` / Backend API 2.0) است که یک **بک‌اند بومی Vulkan** (`--backend vulkan`) به آن اضافه شده است.  
هدف اصلی این پروژه اجرای کاملاً روان و سبک کامپوزیتور با انیمیشن پنجره‌ها در **محیط‌های بدون روت و بدون `/dev/dri` یا DMA-BUF** (مانند محیط `glibc` در Termux + Termux:X11 روی اندروید) با کمترین تاخیر ورودی و کمترین فشار روی **Adreno 610 (درایور Mesa Turnip)** است.

---

## ✨ ویژگی‌ها و بهینه‌سازی‌های انجام‌شده

- 🖼️ **کپچر پیکس‌مپ X11 بدون نیاز به روت (`MIT-SHM`):**
  - دریافت تصویر پنجره‌ها از طریق `xcb_shm_get_image` (`xcb-shm`) همراه با مسیر جایگزین `xcb_get_image` — بدون نیاز به DMA-BUF یا دسترسی کرنل.
- 🎯 **سینک ناحیه‌ای تغییرات (`invalidate_image`):**
  - اتصال رویداد `ev_damage_notify` در `src/event.c` به بک‌اند ولکان تا فقط مستطیلِ آسیب‌دیده (`dirty_x1..dirty_y2`) از X11 منتقل شود.
  - پنجره‌های ثابت (پس‌زمینه، پنل و برنامه‌های بدون تغییر) حین انیمیشن به‌هیچ‌وجه دوباره کپی یا آپلود نمی‌شوند.
- 🧩 **RenderPass دسته‌ای (Batched RenderPass) سازگار با GMEM آدرنو:**
  - دستورات متوالی رسم پنجره‌ها روی یک هدف در یک `VkRenderPass` واحد تجمیع می‌شوند تا از تخلیه و بارگذاری مکرر حافظه کاشی (GMEM) تراشه Adreno 610 جلوگیری شود.
- ⚡ **شیدر مسیر سریع بدون انشعاب و حذف Blend روی پنجره‌های مات:**
  - شیدر سبک `vk_blit_fast.frag` بدون دستور شرطی (`if`)، بدون فراخوانی `textureSize()` در هر پیکسل و بدون نمونه‌برداری اضافه از ماسک.
  - خاموش شدن خودکار `blendEnable` برای پنجره‌های مات ۲۴ بیتی (`alpha = 1.0`) که پهنای‌باند خواندن از GMEM را تقریباً نصف می‌کند.
  - استفاده از `VK_FILTER_NEAREST` در مقیاس ۱:۱ (۱ تکسل برای هر پیکسل) و سوییچ خودکار به `VK_FILTER_LINEAR` فقط هنگام انیمیشن زوم.
- 🔄 **Double-Buffering فریم‌ها و آزادسازی تاخیری منابع:**
  - استفاده از ۲ فریم هم‌زمان (`VK_MAX_FRAMES_IN_FLIGHT = 2`) با بافرهای مجزای `VBO/IBO/Staging` در هر فریم و آزادسازی بدون توقف منابع پس از اتمام Fence (حذف کامل لگ ناشی از `vkDeviceWaitIdle`).
- 💪 **تبدیل پیکسلی ARM64 NEON:**
  - کپی ۶۴ بایتی بازشده (Unrolled) با دستورالعمل‌های NEON برای ست کردن کانال آلفای `0xFF` در پیکس‌مپ‌های ۲۴ بیتی.
- 📊 **پشتیبانی واقعی از `buffer_age` و `use-damage`:**
  - ردیابی سن هر تصویر Swapchain تا فقط بخش‌های تغییریافته صفحه دوباره رسم و کپی شوند.
- 🛠️ **کامپایل خودکار شیدرها به SPIR-V:**
  - تبدیل شیدرهای GLSL به هدر C در زمان بیلد از طریق `spv2c.py` با `glslc` یا `glslangValidator`.

---

## ⚠️ محدودیت‌های فعلی

- تمرکز این نسخه روی **روانی انیمیشن پنجره‌ها، مصرف ناچیز GPU و حداقل تاخیر ورودی (موس و لمس)** است.
- قابلیت **Blur فعلاً غیرفعال/استاب شده است** (`BACKEND_QUIRK_SLOW_BLUR`) تا به GPU موبایل فشار اضافی وارد نشود.

---

## 📱 مشخصات دستگاه مورد تست

- **مدل گوشی:** Xiaomi Redmi Note 13 4G
- **تراشه و پردازنده گرافیکی:** Qualcomm Snapdragon 685 — Adreno (TM) 610
- **درایور ولکان:** Mesa Turnip (از طریق `/dev/kgsl-3d0`)
- **سیستم‌عامل و محیط:** Android 15 (HyperOS) · محیط بومی `glibc` در Termux بدون روت · Termux:X11 · دسکتاپ XFCE4 (تم `WhiteSur-Light`)

---

## 🔧 راهنمای بیلد در محیط Termux `glibc`

```bash
meson setup build-vk-rel --buildtype=release -Dvulkan=true
ninja -C build-vk-rel
patchelf --set-interpreter "$GLIBC/lib/ld-linux-aarch64.so.1" \
         --set-rpath "$GLIBC/lib:$GLIBC/lib64" \
         ./build-vk-rel/src/picom
```

---

## ⚙️ کانفیگ سبک پیشنهادی (`picom.conf`)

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

## 🙏 قدردانی و تشکر

- تشکر ویژه از **ChatGPT** بابت همراهی و ایده‌ها در طول مسیر.
- و تشکر **فوق‌ویژه از Gemini Hydrogen** بابت تمام کدنویسی، طراحی معماری، دیباگ و بهینه‌سازی‌های بک‌اند ولکان.

&lt;/div&gt;
