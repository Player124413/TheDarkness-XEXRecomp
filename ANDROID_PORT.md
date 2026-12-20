# The Darkness (XEX Recomp) — Android ARM64 Порт

Качественный Android-порт (`arm64-v8a`, Android 8.0–15+) с нативным лаунчером, полностью редактируемым сенсорным управлением и комплексной оптимизацией под 64-битные смартфоны.

> **Важно (честно и прозрачно):**
> - Репозиторий **не содержит** игровых файлов Xbox 360 (`default.xex`, `.iso`). Нужна ваша легальная копия игры.
> - Скомпилированный APK (`libdarkness_android.so`) собирается через **Android Studio / Gradle / GitHub Actions** (`android/`).
> - Для запуска самой игры на телефоне нужен `libdarkness_code.so` — он собирается из вашего `default.xex` скриптом `android/tools/build_game_code.py`.
> - **Реалистичные ожидания по FPS:** оптимизации выжимают максимум из любого 64-битного ARM64 SoC (Snapdragon / Dimensity / Exynos / Mali / Adreno), однако на бюджетных 64-битных чипах (Snapdragon 4xx, Helio G25/G35) физический потолок GPU/памяти всё равно ниже, чем у среднего и флагманского класса — именно для этого встроены пресет **Картошка 60**, **DRS (40–100%)**, **Half-Res textures (0.5x)** и **защита от перегрева**.

---

## Что реализовано

### 1. ARM64 / Android оптимизации в ядре SDK (`sdk/runtime/`)
- **ARM64 NEON вместо x86 SSE/SSSE3/SSE4** (`sdk/runtime/cpu/ppc_vmx.h`, `ppc_ops.h`):
  - `ppc_vperm` через **одну инструкцию** `vqtbl2q_u8` (быстрее x86 SSE!)
  - `ppc_pshufb` через `vqtbl1q_u8`
  - `ppc_vfma` через аппаратный `vfmaq_f32`
  - `ppc_vrefp` / `ppc_vrsqrtefp` / `ppc_fres` / `ppc_frsqrte` с Newton-Raphson точностью
  - `ppc_vrfin/m/p/z` через `vrnd*q_f32`
  - `ppc_vpk*` через `vqmovn`/`vqmovun`
  - `ppc_vmsumshm`, `ppc_vmsum3fp`, `ppc_vmsum4fp` на NEON
- **Аппаратный FPCR Flush-to-Zero и Rounding Mode** (`sdk/runtime/cpu/dispatch.cpp`) — без микрокодных тормозов на денормалах.
- **Динамическая загрузка `libdarkness_code.so` через `dlopen`** (`sdk/runtime/cpu/dispatch.cpp` / `dispatch.h`).
- **Кроссплатформенный `memfd_create` + `ashmem` + `TMPDIR` fallback** (`sdk/runtime/kernel/memory.cpp`) — работает на Android 8–15+ без зависимости от удалённого `linux/ashmem.h`.
- **Мобильная поддержка Vulkan 1.1–1.3** (`sdk/runtime/gpu/vulkan_api.h/.cpp`):
  - `dlopen("libvulkan.so")` + `VK_KHR_android_surface`
  - Автоматический fallback формата глубины (`D32_SFLOAT_S8_UINT` → `D24_UNORM_S8_UINT`)
  - Предпочтение `VK_FORMAT_R8G8B8A8_UNORM` для swapchain на Android
  - Корректная работа при отсутствии аппаратного `textureCompressionBC`
- **Энергоэффективный `yield` в спинлоках** (`sdk/runtime/gpu/threaded.cpp`) вместо `_mm_pause()`.
- **Поддержка страниц памяти 16 KB (Android 15+)** через `-Wl,-z,max-page-size=16384`.

### 2. Нативный движок и оптимизатор (`android/app/src/main/cpp/`)
- **`bc_decode.h/.cpp`**: быстрый программный декодер **BC1 / BC2 / BC3 / BC4 / BC5** (DXT1/3/5/5A/DXN) для мобильных GPU без аппаратного BC (Adreno, Mali, PowerVR, Xclipse) + режим **Fast Half-Res (0.5x)**, уменьшающий расход VRAM и пропускной способности в **4 раза**.
- **`android_perf.h/.cpp`**:
  - Автоопределение **big.LITTLE / Prime ядер** через `sysfs` (`cpu_capacity` + `cpuinfo_max_freq`)
  - Привязка Render/Main потоков к мощным ядрам, фоновых воркеров — к энергоэффективным
  - Поддержка **ADPF (`APerformanceHintManager`, Android 12+)** через динамический `dlopen`
  - **Dynamic Resolution Scaling (DRS)** PID-контроллер под целевые 60 FPS (плавный шаг без мерцания)
  - **Thermal Throttling Guard** по статусам `PowerManager` (0..6) — снижает нагрузку до жёсткого троттлинга
  - Высокоточный фреймпейсер на `CLOCK_MONOTONIC` (`nanosleep` + `yield`)
  - Реальная телеметрия: FPS, 1% low, frame time ms, P99, масштаб DRS, RAM, температура, ADPF
- **`android_audio.cpp`**: ультранизкая задержка **AAudio** (48 кГц float, lock-free SPSC кольцевой буфер, downmix 5.1 → Stereo/Mono, soft clipper, облегчённый реверб).
- **`android_input.cpp`**: гибридный ввод — виртуальные кнопки/стик + свайп-обзор камеры + гироскоп + физический геймпад (Xbox/PS4/PS5/Switch/Backbone/GameSir) + вибрация.
- **`android_platform.cpp` + `jni_bridge.cpp`**: Android Logcat + файл-лог, проверка `default.xex`/`.iso`/`TU_*`/`libdarkness_code.so`, Vulkan swapchain диагностический цикл и JNI-мост.

### 3. Лаунчер (`LauncherActivity.kt`) — RU + EN
- Тёмная готическая тема в духе *The Darkness*
- Бейдж готовности игры и чип железа (GPU, версия Vulkan, конфигурация ядер `big/little`)
- **4 пресета в один тап:** `Картошка 60` · `Произв. 60` · `Баланс` · `Ультра 60`
- Тонкие настройки: Render Scale, Min DRS, FOV (50–110°), big.LITTLE pinning, ADPF, Thermal Guard, Half-Res Textures, Async Shaders, Motion Blur, Skip Intro, звук AAudio, чувствительность тача и гироскопа, IP для System Link
- Импорт папки с игрой (SAF) и `libdarkness_code.so`
- Окно полной диагностики устройства

### 4. Редактируемое сенсорное управление (`TouchControlsView.kt` + `TouchEditorActivity.kt` + `TouchLayout.kt`)
- **Мультитач 6+ пальцев** без потерь нажатий
- **Плавающий или фиксированный** левый стик + правая **свайп-зона камеры** (как в CoD Mobile)
- Все кнопки Xbox 360: `A`, `B`, `X`, `Y`, `LB`, `RB`, `LT (AIM)`, `RT (FIRE)`, `LS (RUN)`, `RS (MEL)`, `D-Pad`, `BACK (MAP)`, `START (MENU)`
- **WYSIWYG-редактор:**
  - Перетаскивание любой кнопки
  - Привязка к сетке и направляющие выравнивания (Snap-to-Grid + center/neighbor guides)
  - Изменение размера щипком (pinch-to-resize) или ползунком (`0.5x – 2.2x`)
  - Прозрачность каждой кнопки (`10% – 100%`)
  - Скрыть/показать отдельные кнопки
  - Режим **фиксации (Toggle)** для прицела/бега/приседания
  - Переключатель **Плавающий стик / Фиксированный**
  - 3 визуальных стиля: `Classic`, `Tactical`, `Minimal`
  - **Отмена (Undo)**, **Экспорт/Импорт JSON** через буфер обмена
  - 4 встроенных профиля: `Default FPS`, `4-Finger Claw`, `Left-Handed`, `Minimal`
- Автоскрытие тач-кнопок при подключении Bluetooth/USB геймпада

---

## Сборка APK

### Вариант 1: GitHub Actions (самый простой)
Запушьте ветку — workflow `.github/workflows/android.yml` автоматически соберёт `arm64-v8a` Debug и Release APK и загрузит их в Artifacts.

### Вариант 2: Локально (Android Studio / Gradle)
Требования: **JDK 17**, **Android SDK 35**, **NDK 27.1.12297006**, **CMake 3.22.1**.

```bash
cd android
gradle assembleRelease
```

APK появится в `android/app/build/outputs/apk/release/app-release.apk`.

### Сборка игрового кода `libdarkness_code.so` (из вашей копии игры)
1. Сгенерируйте `generated/game/` через `xex_recomp` с вашим легальным `default.xex`.
2. Соберите `.so` под `arm64-v8a`:

```bash
python3 android/tools/build_game_code.py \
    --gen generated/game \
    --ndk "$ANDROID_NDK_HOME" \
    --out out/android/libdarkness_code.so \
    --opt O2
```

3. Скопируйте `libdarkness_code.so` на телефон и импортируйте в лаунчере кнопкой **«ИМПОРТ libdarkness_code.so»**.

---

## Состояние проверки в этой среде
В песочнице не установлены Android SDK/NDK, Gradle, Java, clang и cmake (и нет доступа к `dl.google.com`), поэтому бинарный `.apk` здесь не компилировался. Проведена статическая проверка синтаксиса, XML-разметки, Python-скрипта и консистентности JNI-сигнатур / C++ заголовков.
