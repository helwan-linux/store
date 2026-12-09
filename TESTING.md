# دليل تجربة Helwan Store 1.1 (على حلوان / Arch)

> الكود اتفحص هنا بـ compile + اختبارات للجزء غير الرسومي. أما واجهة GTK نفسها
> فمتجرّبتش على شاشة حقيقية، فالخطوات دي هي أول اختبار فعلي ليها.

## 0) المتطلبات
```bash
sudo pacman -S --needed base-devel gtk3 libayatana-appindicator polkit gettext pacman-contrib libnotify
```

## 1) البناء والاختبارات الآلية
```bash
cd store-main/store
make                 # لازم يخلص بدون warnings ويطلع ./hel-store و po/ar.mo
make check           # اختبارات المنطق + الباك إند (pacman وهمي) -> لازم "0 failures" مرتين
./hel-store --version
```

## 2) افتراض لازم نتأكد منه الأول (المعاينة من غير root)
المعاينة بتعتمد إن `pacman -p` بيشتغل بدون صلاحيات:
```bash
pacman -S --needed --noconfirm --color=never -p --print-format %n vlc
pacman -Rs --noconfirm --color=never -p --print-format %n cowsay   # بعد تثبيت cowsay
```
المتوقع: قائمة أسماء، بدون طلب باسورد. لو طلب root أو فشل، ابعتلي الناتج.

## 3) تشغيل من مجلد المصدر
```bash
./hel-store
```
| الخطوة | المتوقع |
|---|---|
| الفتح | النافذة تظهر فوراً وفيها "Loading packages..." ثم القائمة (مفيش تهنيج) |
| الشكل | نص مقروء على خلفية داكنة، خانة البحث واضحة |
| بحث `image editor` | يطلع حزم فيها الكلمتين (في الاسم أو الوصف) |
| `Ctrl+F` | يركّز على خانة البحث |
| تصنيف Development | مفيهوش مكتبات `lib*` ولا `python-*` |
| ضغط على عنوان عمود | الترتيب يشتغل (الحالة: التحديثات الأول) |
| دبل-كليك على حزمة | تفاصيل كاملة (اعتماديات، أحجام، رابط...) |
| شريط الحالة | "Showing X of Y packages" بيتغير مع الفلاتر |

## 4) تثبيت وحذف (حزمة صغيرة آمنة)
```bash
tail -f ~/.local/state/hel-store/operations.log   # في ترمنال تاني
```
1. اختار `cowsay` ← Install ← لازم تظهر نافذة معاينة فيها الحزم والأحجام ← Install ← باسورد polkit.
2. شريط التقدم يطلع تدريجي ومش بيرجع لورا، و"Show details" يعرض خرج pacman.
3. بعد النجاح القائمة تتحدث لوحدها والحالة تبقى Installed.
4. Remove ← معاينة بالمساحة اللي هتتحرر ← Remove.

## 5) الحماية
- اختار `linux` (أو `pacman` / `glibc` / `systemd`) ← Remove ← لازم يترفض برسالة، ومفيش طلب باسورد.
- نفس الشيء من الترمنال لازم يحصل لو حطيت اسم حزمة في `/etc/hel-store/protected.conf` ثم جربت تحذفها.

## 6) قفل pacman
```bash
sudo touch /var/lib/pacman/db.lck
# جرّب Install من البرنامج -> رسالة واضحة عن db.lck
sudo rm /var/lib/pacman/db.lck
```

## 7) فخ الترقية الجزئية
لو فيه تحديثات معلّقة (`checkupdates | wc -l` أكبر من صفر) ← اختار أي حزمة ← Install ← لازم يظهر
تحذير أحمر وزر **Upgrade System First**.

## 8) العربي
```bash
locale -a | grep -i ar_            # لازم يكون فيه locale عربي (مثلاً ar_EG.utf8)
sudo install -Dm644 po/ar.mo /usr/share/locale/ar/LC_MESSAGES/hel-store.mo
LANG=ar_EG.UTF-8 LANGUAGE=ar ./hel-store
```
المتوقع: واجهة عربية، واتجاه RTL، ورسائل pacman المترجمة (مثل "يوجد 3 تحديثات").
لو مفيش locale عربي: `sudo sed -i 's/^#ar_EG.UTF-8/ar_EG.UTF-8/' /etc/locale.gen && sudo locale-gen`

## 9) نسخة واحدة + الـ tray
```bash
./hel-store & sleep 2; ./hel-store      # التانية تطلّع النافذة الأولى وتخرج
```
- اقفل النافذة: لو فيه tray (KDE/XFCE/...) تختفي، ولو مفيش (GNOME بدون extension) البرنامج يقفل بدل ما يتخفى للأبد.
- من أيقونة الـ tray: Check for Updates عدة مرات ورا بعض ← مفيش تهنيج ولا crash.

## 10) فحص الذاكرة والـ threads (اختياري لكن مهم)
```bash
make clean && make CFLAGS="-O1 -g -fsanitize=address,undefined"
./hel-store 2>&1 | tee /tmp/asan.log      # استخدمه شوية: ثبّت/احذف/ابحث/اقفل
grep -E "ERROR|runtime error" /tmp/asan.log
# أو race detection:
make clean && make CFLAGS="-O1 -g -fsanitize=thread" && ./hel-store
```
أي سطر `ERROR: AddressSanitizer` أو `WARNING: ThreadSanitizer` ابعتهولي.
(تحذيرات GTK/GLib الداخلية عن leaks طبيعية، المهم الأخطاء اللي فيها `ui_window.c` أو `backend_alpm.c`.)

## 11) أداء
```bash
pacman -Sl | wc -l                                  # عدد الحزم
time ./hel-store --version                          # للمقارنة فقط
```
وقت ظهور النافذة المفروض أقل من ثانية، والقائمة تكتمل خلال ثواني حتى مع ~15 ألف حزمة.
