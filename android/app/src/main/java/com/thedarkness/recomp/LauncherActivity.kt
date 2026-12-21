package com.thedarkness.recomp

import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import org.json.JSONObject
import java.io.File

class LauncherActivity : AppCompatActivity() {

    private lateinit var store: SettingsStore
    private lateinit var settings: AppSettings

    private lateinit var statusBadge: TextView
    private lateinit var devicePill: TextView
    private lateinit var fileCheckText: TextView
    private lateinit var driverStatusText: TextView
    private lateinit var presetRow: LinearLayout

    private val pickDriverZip = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            importDriverZip(uri)
        }
    }

    private fun importDriverZip(uri: Uri) {
        val statusMsg = TextView(this).apply {
            text = "Распаковка и проверка ARM64 драйвера..."
            textSize = 13f
            setPadding(dp(20), dp(14), dp(20), dp(10))
        }
        val bar = android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply {
            isIndeterminate = true
            setPadding(dp(20), 0, dp(20), dp(14))
        }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(statusMsg)
            addView(bar)
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("Импорт GPU драйвера")
            .setView(box)
            .setCancelable(false)
            .create()
        dialog.show()

        Thread {
            val res = GpuDriverManager.importZip(applicationContext, uri)
            runOnUiThread {
                if (dialog.isShowing) dialog.dismiss()
                when (res) {
                    is DriverImportResult.Success -> {
                        settings.customDriverId = res.info.id
                        store.save(settings)
                        refreshDriverCard()
                        promptRestartForDriver("Импортирован драйвер:\n${res.info.name} ${res.info.driverVersion}\n(${res.info.libraryName})\n\nПерезапустить приложение, чтобы применить его сейчас?")
                    }
                    is DriverImportResult.Error -> {
                        AlertDialog.Builder(this)
                            .setTitle("Ошибка импорта драйвера")
                            .setMessage(res.message)
                            .setPositiveButton("OK", null)
                            .show()
                    }
                }
            }
        }.start()
    }

    private fun pushCustomDriverToNative() {
        val info = GpuDriverManager.getDriverById(this, settings.customDriverId)
        NativeBridge.nativeSetCustomDriver(info?.dirPath ?: "", info?.libraryName ?: "", settings.gpuTurbo)
    }

    private fun promptRestartForDriver(message: String) {
        AlertDialog.Builder(this)
            .setTitle("GPU драйвер изменён")
            .setMessage(message)
            .setPositiveButton("Перезапустить") { _, _ ->
                val intent = packageManager.getLaunchIntentForPackage(packageName)
                if (intent != null) {
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
                    startActivity(intent)
                }
                kotlin.system.exitProcess(0)
            }
            .setNegativeButton("Позже", null)
            .show()
    }

    private val pickGameFolder = registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri: Uri? ->
        if (uri != null) {
            try {
                contentResolver.takePersistableUriPermission(
                    uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                )
            } catch (_: SecurityException) {
                // Provider may not offer persistable grants; immediate copy still works
            }
            settings.gameDirUri = uri.toString()
            store.save(settings)
            startGameFolderImport(uri)
        }
    }

    private fun startGameFolderImport(treeUri: Uri) {
        val cancel = java.util.concurrent.atomic.AtomicBoolean(false)
        val statusMsg = TextView(this).apply {
            text = "Scanning folder..."
            textSize = 13f
            setPadding(dp(20), dp(14), dp(20), dp(10))
        }
        val bar = android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply {
            isIndeterminate = true
            setPadding(dp(20), 0, dp(20), dp(14))
        }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(statusMsg)
            addView(bar)
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("Importing Game Files")
            .setView(box)
            .setCancelable(false)
            .setNegativeButton("Cancel") { _, _ -> cancel.set(true) }
            .create()
        dialog.show()

        Thread {
            val res = GameImporter.importTree(applicationContext, treeUri, cancel) { p ->
                runOnUiThread {
                    if (p.totalFiles > 0) {
                        bar.isIndeterminate = false
                        bar.max = p.totalFiles
                        bar.progress = p.filesDone
                    }
                    val mb = p.bytesCopied / (1024.0 * 1024.0)
                    statusMsg.text = "${p.filesDone}/${p.totalFiles} · ${String.format("%.1f MB", mb)}\n${p.currentName}"
                }
            }
            runOnUiThread {
                if (dialog.isShowing) dialog.dismiss()
                refreshStatus()
                val mb = res.totalBytes / (1024.0 * 1024.0)
                val msg = if (res.cancelled) {
                    "Import cancelled (${res.copied} copied, ${res.skipped} skipped)"
                } else {
                    "Imported ${res.copied} files (${String.format("%.1f MB", mb)}), ${res.skipped} skipped, ${res.failed} failed"
                }
                Toast.makeText(this, msg, Toast.LENGTH_LONG).show()
            }
        }.start()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        installJavaCrashHandler()
        store = SettingsStore(this)
        settings = store.load()
        NativeBridge.attachVibrator(this)

        if (NativeBridge.loaded) {
            GameImporter.extractBundledShaders(this)
            // Must be set BEFORE nativeInit() calls LoadVulkan() / ProbeVulkanCapsOnly()!
            pushCustomDriverToNative()
            NativeBridge.nativeInit(filesDir.absolutePath, cacheDir.absolutePath, applicationInfo.nativeLibraryDir)
            NativeBridge.nativeScanGameFiles(GameImporter.activeAssetsDir(this).absolutePath)
            store.pushToNative(settings)
        }

        val root = ScrollView(this).apply {
            setBackgroundColor(Color.parseColor("#0A0A0E"))
            isFillViewport = true
        }
        val body = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(16), dp(20), dp(24))
        }
        root.addView(body)

        // Hero banner
        body.addView(buildHeroCard())
        body.addView(spaceV(12))

        // Two-column dashboard (landscape phones/tablets)
        val columns = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            isBaselineAligned = false
        }
        val leftCol = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = dp(10)
            }
        }
        val rightCol = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = dp(10)
            }
        }

        // Left: Game Files + GPU Driver (Turnip/Adreno) + Performance Presets & Optimizer
        leftCol.addView(buildFilesCard())
        leftCol.addView(spaceV(12))
        leftCol.addView(buildGpuDriverCard())
        leftCol.addView(spaceV(12))
        leftCol.addView(buildPerfCard())

        // Right: Controls + Audio + System Link + Diagnostics
        rightCol.addView(buildControlsCard())
        rightCol.addView(spaceV(12))
        rightCol.addView(buildAudioCard())
        rightCol.addView(spaceV(12))
        rightCol.addView(buildMultiplayerCard())

        columns.addView(leftCol)
        columns.addView(rightCol)
        body.addView(columns)

        setContentView(root)
        refreshStatus()
    }

    override fun onResume() {
        super.onResume()
        settings = store.load()
        refreshStatus()
    }

    private fun buildHeroCard(): LinearLayout {
        val card = makeCard(bg = "#140D12", border = "#4A1C22")
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }

        val left = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        left.addView(TextView(this).apply {
            text = getString(R.string.app_name).uppercase()
            textSize = 28f
            typeface = Typeface.create("sans-serif-black", Typeface.BOLD)
            setTextColor(Color.WHITE)
            letterSpacing = 0.08f
        })
        left.addView(TextView(this).apply {
            text = getString(R.string.subtitle)
            textSize = 12.5f
            setTextColor(Color.parseColor("#E8A838"))
        })

        val badgeRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(8), 0, 0)
        }
        statusBadge = makePill("...", "#333344")
        devicePill = makePill("ARM64 · Vulkan", "#1E2230")
        badgeRow.addView(statusBadge)
        badgeRow.addView(spaceH(8))
        badgeRow.addView(devicePill)
        left.addView(badgeRow)

        val actions = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val editBtn = Button(this).apply {
            text = getString(R.string.edit_controls)
            isAllCaps = true
            textSize = 12f
            setTextColor(Color.WHITE)
            background = roundBg("#232332", "#40405A", 10)
            setPadding(dp(16), dp(10), dp(16), dp(10))
            setOnClickListener { startActivity(Intent(this@LauncherActivity, TouchEditorActivity::class.java)) }
        }
        val playBtn = Button(this).apply {
            text = "▶  ${getString(R.string.play)}"
            isAllCaps = true
            textSize = 15f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(Color.WHITE)
            background = roundBg("#D12F2F", "#FF5A5A", 10)
            setPadding(dp(26), dp(12), dp(26), dp(12))
            setOnClickListener {
                store.save(settings)
                store.pushToNative(settings)
                startActivity(Intent(this@LauncherActivity, GameActivity::class.java))
            }
        }
        actions.addView(editBtn)
        actions.addView(spaceH(10))
        actions.addView(playBtn)

        row.addView(left)
        row.addView(actions)
        card.addView(row)
        return card
    }

    private fun buildFilesCard(): LinearLayout {
        val card = makeCard()
        card.addView(sectionTitle(getString(R.string.section_files)))
        fileCheckText = TextView(this).apply {
            textSize = 12.5f
            setTextColor(Color.parseColor("#C2C2D4"))
            setPadding(0, dp(4), 0, dp(8))
        }
        card.addView(fileCheckText)

        val btnRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        btnRow.addView(Button(this).apply {
            text = getString(R.string.import_game)
            textSize = 11.5f
            setTextColor(Color.WHITE)
            background = roundBg("#242434", "#3E3E56", 8)
            setOnClickListener { pickGameFolder.launch(null) }
        })
        btnRow.addView(spaceH(8))
        btnRow.addView(Button(this).apply {
            text = "Info"
            textSize = 11.5f
            setTextColor(Color.WHITE)
            background = roundBg("#1E2430", "#354058", 8)
            setOnClickListener { showDiagnosticsDialog() }
        })
        btnRow.addView(spaceH(8))
        btnRow.addView(Button(this).apply {
            text = "Copy Log"
            textSize = 11.5f
            setTextColor(Color.WHITE)
            background = roundBg("#2B1E28", "#6B3344", 8)
            setOnClickListener { copyAndShowLog() }
        })
        card.addView(btnRow)
        return card
    }

    private fun buildGpuDriverCard(): LinearLayout {
        val card = makeCard(bg = "#131820", border = "#263B54")
        card.addView(sectionTitle("GPU ДРАЙВЕР (TURNIP / ADRENO)"))

        driverStatusText = TextView(this).apply {
            textSize = 12f
            setTextColor(Color.parseColor("#B8D4F0"))
            setPadding(0, dp(4), 0, dp(8))
        }
        card.addView(driverStatusText)

        val btnRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        btnRow.addView(Button(this).apply {
            text = "ИМПОРТ .ZIP"
            textSize = 11.5f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(Color.WHITE)
            background = roundBg("#1D4E7A", "#3B82C4", 8)
            setOnClickListener {
                pickDriverZip.launch(arrayOf("application/zip", "application/octet-stream", "*/*"))
            }
        })
        btnRow.addView(spaceH(8))
        btnRow.addView(Button(this).apply {
            text = "ВЫБРАТЬ / УДАЛИТЬ"
            textSize = 11.5f
            setTextColor(Color.WHITE)
            background = roundBg("#232A38", "#3E4C66", 8)
            setOnClickListener { showDriverPickerDialog() }
        })
        card.addView(btnRow)

        card.addView(spaceV(6))
        card.addView(makeSwitchRow("GPU Turbo Mode (макс. частоты Adreno)", settings.gpuTurbo) { checked ->
            settings.gpuTurbo = checked
            store.save(settings)
            if (NativeBridge.loaded) pushCustomDriverToNative()
        })

        refreshDriverCard()
        return card
    }

    private fun refreshDriverCard() {
        if (!::driverStatusText.isInitialized) return
        val active = GpuDriverManager.getDriverById(this, settings.customDriverId)
        val count = GpuDriverManager.listDrivers(this).size
        driverStatusText.text = if (active != null) {
            val ver = if (active.driverVersion.isNotBlank()) " · ${active.driverVersion}" else ""
            val meta = listOf(active.vendor, active.libraryName).filter { it.isNotBlank() }.joinToString(" · ")
            "Активен: ${active.name}$ver\n$meta  (импортировано: $count)"
        } else {
            "Активен: Системный драйвер (по умолчанию)\nИмпортировано Turnip/Adreno: $count  ·  Поддерживаются AdrenoTools .zip"
        }
    }

    private fun showDriverPickerDialog() {
        val drivers = GpuDriverManager.listDrivers(this)
        val labels = mutableListOf("Системный драйвер (по умолчанию)")
        drivers.forEach { d ->
            val ver = if (d.driverVersion.isNotBlank()) " (${d.driverVersion})" else ""
            labels.add("${d.name}$ver\n${d.libraryName}")
        }
        val currentIdx = if (settings.customDriverId.isBlank()) {
            0
        } else {
            val idx = drivers.indexOfFirst { it.id == settings.customDriverId }
            if (idx >= 0) idx + 1 else 0
        }

        val builder = AlertDialog.Builder(this)
            .setTitle("Выбор GPU драйвера")
            .setSingleChoiceItems(labels.toTypedArray(), currentIdx) { dialog, which ->
                val newId = if (which == 0) "" else drivers[which - 1].id
                val changed = newId != settings.customDriverId
                settings.customDriverId = newId
                store.save(settings)
                refreshDriverCard()
                dialog.dismiss()
                if (changed) {
                    val title = if (newId.isEmpty()) "Системный драйвер" else drivers[which - 1].name
                    promptRestartForDriver("Выбран драйвер: $title\n\nПерезапустить приложение, чтобы применить его сейчас?")
                }
            }
            .setNegativeButton("Закрыть", null)

        if (currentIdx > 0) {
            val active = drivers[currentIdx - 1]
            builder.setNeutralButton("Удалить выбранный") { _, _ ->
                GpuDriverManager.deleteDriver(this, active.id)
                settings.customDriverId = ""
                store.save(settings)
                refreshDriverCard()
                promptRestartForDriver("Драйвер '${active.name}' удалён. Возврат на системный драйвер.\n\nПерезапустить сейчас?")
            }
        }
        builder.show()
    }

    private lateinit var perfCard: LinearLayout
    private lateinit var perfControlsContainer: LinearLayout

    private fun buildPerfCard(): LinearLayout {
        perfCard = makeCard()
        perfCard.addView(sectionTitle(getString(R.string.section_performance)))

        presetRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(4), 0, dp(8))
        }
        perfCard.addView(presetRow)

        perfControlsContainer = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }
        perfCard.addView(perfControlsContainer)

        rebuildPresetButtons()
        rebuildPerfControls()
        return perfCard
    }

    private fun rebuildPerfControls() {
        perfControlsContainer.removeAllViews()
        perfControlsContainer.addView(makeSliderRow(getString(R.string.render_scale), settings.renderScalePct, 40, 100, "%") {
            settings.renderScalePct = it
            store.save(settings)
            store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSliderRow(getString(R.string.drs_min), settings.drsMinPct, 40, 95, "%") {
            settings.drsMinPct = it
            store.save(settings)
            store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSliderRow(getString(R.string.fov), settings.fov, 50, 110, "°") {
            settings.fov = it
            store.save(settings)
            store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.drs_enable), settings.drsEnabled) {
            settings.drsEnabled = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.big_little_pin), settings.bigLittlePin) {
            settings.bigLittlePin = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.adpf_enable), settings.adpfEnabled) {
            settings.adpfEnabled = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.thermal_guard), settings.thermalGuard) {
            settings.thermalGuard = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.half_res_tex), settings.halfResTextures) {
            settings.halfResTextures = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.async_shaders), settings.asyncShaders) {
            settings.asyncShaders = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.motion_blur), settings.motionBlur) {
            settings.motionBlur = it; store.save(settings); store.pushToNative(settings)
        })
        perfControlsContainer.addView(makeSwitchRow(getString(R.string.skip_intro), settings.skipIntro) {
            settings.skipIntro = it; store.save(settings); store.pushToNative(settings)
        })
    }

    private fun rebuildPresetButtons() {
        presetRow.removeAllViews()
        val presets = listOf(
            PerfPreset.POTATO_60 to getString(R.string.preset_potato),
            PerfPreset.PERFORMANCE_60 to getString(R.string.preset_perf),
            PerfPreset.BALANCED_60 to getString(R.string.preset_balanced),
            PerfPreset.ULTRA_60 to getString(R.string.preset_ultra)
        )
        for ((p, label) in presets) {
            val active = settings.preset == p.id
            presetRow.addView(Button(this).apply {
                text = label
                textSize = 10.5f
                isAllCaps = false
                setTextColor(if (active) Color.WHITE else Color.parseColor("#B0B0C4"))
                background = roundBg(if (active) "#D12F2F" else "#1E1E2A", if (active) "#FF5A5A" else "#333348", 8)
                layoutParams = LinearLayout.LayoutParams(0, dp(36), 1f).apply { marginEnd = dp(4) }
                setPadding(dp(2), 0, dp(2), 0)
                setOnClickListener {
                    store.applyPreset(settings, p)
                    store.save(settings)
                    store.pushToNative(settings)
                    rebuildPresetButtons()
                    rebuildPerfControls()
                }
            })
        }
    }

    private fun buildControlsCard(): LinearLayout {
        val card = makeCard()
        card.addView(sectionTitle(getString(R.string.section_controls)))
        card.addView(TextView(this).apply {
            text = "Active layout: ${settings.activeLayoutName}"
            textSize = 12.5f
            setTextColor(Color.parseColor("#E8A838"))
            setPadding(0, dp(2), 0, dp(6))
        })
        card.addView(makeSliderRow(getString(R.string.touch_sens), (settings.touchLookSens * 100).toInt(), 20, 300, "%") {
            settings.touchLookSens = it / 100f
            store.save(settings)
            store.pushToNative(settings)
        })
        card.addView(makeSliderRow(getString(R.string.gyro_sens), (settings.gyroSens * 100).toInt(), 20, 300, "%") {
            settings.gyroSens = it / 100f
            store.save(settings)
            store.pushToNative(settings)
        })
        card.addView(makeSwitchRow(getString(R.string.gyro_enable), settings.gyroEnabled) {
            settings.gyroEnabled = it; store.save(settings)
        })
        card.addView(makeSwitchRow(getString(R.string.invert_y), settings.invertY) {
            settings.invertY = it; store.save(settings); store.pushToNative(settings)
        })
        card.addView(makeSwitchRow(getString(R.string.haptics), settings.haptics) {
            settings.haptics = it; store.save(settings); store.pushToNative(settings)
        })
        card.addView(makeSwitchRow(getString(R.string.auto_hide_touch), settings.autoHideTouch) {
            settings.autoHideTouch = it; store.save(settings)
        })
        return card
    }

    private fun buildAudioCard(): LinearLayout {
        val card = makeCard()
        card.addView(sectionTitle(getString(R.string.section_audio)))
        card.addView(makeSliderRow(getString(R.string.master_volume), (settings.masterVolume * 100).toInt(), 0, 100, "%") {
            settings.masterVolume = it / 100f
            store.save(settings)
            store.pushToNative(settings)
        })
        card.addView(makeSwitchRow(getString(R.string.low_latency_audio), settings.lowLatencyAudio) {
            settings.lowLatencyAudio = it; store.save(settings); store.pushToNative(settings)
        })
        return card
    }

    private fun buildMultiplayerCard(): LinearLayout {
        val card = makeCard()
        card.addView(sectionTitle(getString(R.string.section_multiplayer)))
        val ipInput = EditText(this).apply {
            hint = "192.168.1.x / VPN IP (UDP 1000, 1001, 28000)"
            setText(settings.joinIp)
            setTextColor(Color.WHITE)
            setHintTextColor(Color.parseColor("#6D6D7F"))
            textSize = 13f
            setBackgroundColor(Color.parseColor("#1D1D28"))
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        ipInput.setOnFocusChangeListener { _, hasFocus ->
            if (!hasFocus) {
                settings.joinIp = ipInput.text.toString().trim()
                store.save(settings)
            }
        }
        card.addView(ipInput)
        return card
    }

    private fun refreshStatus() {
        if (!NativeBridge.loaded) {
            statusBadge.text = "UI PREVIEW"
            fileCheckText.text = "Native library not compiled in this preview."
            refreshDriverCard()
            return
        }
        refreshDriverCard()
        NativeBridge.nativeScanGameFiles(GameImporter.activeAssetsDir(this).absolutePath)
        val status = JSONObject(NativeBridge.nativeGetStatusJson())
        val diag = JSONObject(NativeBridge.nativeGetDiagnosticsJson())
        val hasGame = status.optBoolean("hasXex") || status.optBoolean("hasIso")
        val hasCode = status.optBoolean("hasCodeSo")
        val hasShaders = status.optBoolean("hasShaders")
        val shaderMb = status.optLong("shaderBytes", 0L) / (1024.0 * 1024.0)
        val ready = status.optBoolean("ready")

        statusBadge.text = when {
            ready -> getString(R.string.status_ready)
            !hasGame -> getString(R.string.status_missing)
            !hasCode -> getString(R.string.status_code_missing)
            else -> getString(R.string.status_ready)
        }
        statusBadge.background = roundBg(
            if (ready) "#163B28" else "#3B1E18",
            if (ready) "#2EB872" else "#D12F2F",
            20
        )

        val gpuName = diag.optString("gpu", "Vulkan")
        val vkVer = diag.optString("vulkan", "?")
        val bigC = diag.optInt("bigCores", 0)
        val litC = diag.optInt("littleCores", 0)
        devicePill.text = "$gpuName · Vk $vkVer · ${bigC}B/${litC}L"

        val mark = { ok: Boolean -> if (ok) "✓" else "○" }
        fileCheckText.text = buildString {
            append("${mark(hasGame)} Game Assets (default.xex / .iso)\n")
            append("${mark(status.optBoolean("hasUpdate"))} Title Update #1 (optional)\n")
            append("${mark(hasCode)} Compiled ARM64 Code (libdarkness_code.so)\n")
            append("${mark(hasShaders)} SPIR-V Shaders (${String.format("%.1f MB", shaderMb)})\n")
            append("${mark(status.optBoolean("vulkanOk"))} Vulkan GPU Ready (HW BC: ${diag.optBoolean("bcHw")})")
            if (!hasGame) {
                append("\n\nUSB path: ${GameImporter.preferredAssetsDir(this@LauncherActivity).absolutePath}")
            }
            if (!hasCode) {
                val err = status.optString("codeError").ifEmpty { NativeBridge.codeLoadError }
                if (err.isNotEmpty()) append("\n\nCode load error:\n$err")
                else append("\n\n${getString(R.string.status_preview_note)}")
            }
        }
    }

    private fun showDiagnosticsDialog() {
        val text = if (NativeBridge.loaded) {
            val d = JSONObject(NativeBridge.nativeGetDiagnosticsJson())
            val s = JSONObject(NativeBridge.nativeGetStatusJson())
            buildString {
                append("SoC: ${d.optString("soc")}\n")
                append("GPU: ${d.optString("gpu")}\n")
                append("Vulkan API: ${d.optString("vulkan")}\n")
                append("Cores: ${d.optInt("cores")} (${d.optInt("bigCores")} big, ${d.optInt("littleCores")} little)\n")
                append("Max Clock: ${String.format("%.2f GHz", d.optDouble("maxFreqGhz"))}\n")
                append("RAM: ${d.optInt("ramUsedMb")} / ${d.optInt("ramTotalMb")} MB\n")
                append("HW BC Compression: ${d.optBoolean("bcHw")} (SW BC1-BC5 decoder ready)\n")
                append("Push Descriptors: ${d.optBoolean("pushDesc")}\n")
                append("Android ADPF Boost: ${d.optBoolean("adpf")}\n")
                append("Thermal Status: ${d.optInt("thermal")}\n")
                append("Code SO: ${s.optString("codeSoPath").ifEmpty { "missing" }}\n")
                val err = s.optString("codeError").ifEmpty { NativeBridge.codeLoadError }
                if (err.isNotEmpty()) append("Code Error: $err\n")
                append("SPIR-V Shaders: ${String.format("%.2f MB", s.optLong("shaderBytes", 0L) / (1024.0 * 1024.0))}\n")
                append("Engine Running: ${s.optBoolean("engineRunning")}")
            }
        } else {
            "Native diagnostics unavailable."
        }
        AlertDialog.Builder(this)
            .setTitle(getString(R.string.section_diagnostics))
            .setMessage(text)
            .setPositiveButton("OK", null)
            .setNeutralButton("Copy Log") { _, _ -> copyAndShowLog() }
            .show()
    }

    private fun installJavaCrashHandler() {
        val prev = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, ex ->
            try {
                val logsDir = File(filesDir, "logs").apply { mkdirs() }
                val trace = buildString {
                    append("Thread: ${thread.name}\n")
                    append(ex.stackTraceToString())
                }
                File(logsDir, "java_crash_last.txt").writeText(trace)
            } catch (_: Exception) {
            }
            prev?.uncaughtException(thread, ex)
        }
    }

    private fun buildFullLogReport(): String {
        return buildString {
            append("=== DEVICE ===\n")
            append("Model: ${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}\n")
            append("Android: ${android.os.Build.VERSION.RELEASE} (SDK ${android.os.Build.VERSION.SDK_INT})\n")
            if (NativeBridge.loaded) {
                try {
                    val d = JSONObject(NativeBridge.nativeGetDiagnosticsJson())
                    val s = JSONObject(NativeBridge.nativeGetStatusJson())
                    append("SoC: ${d.optString("soc")} | GPU: ${d.optString("gpu")} | Vk: ${d.optString("vulkan")}\n")
                    val drv = GpuDriverManager.getDriverById(this@LauncherActivity, settings.customDriverId)
                    append("Driver: ${if (drv != null) "${drv.name} (${drv.libraryName})" else "System default"} | Turbo: ${settings.gpuTurbo}\n")
                    append("HW BC: ${d.optBoolean("bcHw")} | PushDesc: ${d.optBoolean("pushDesc")} | ADPF: ${d.optBoolean("adpf")}\n")
                    append("RAM: ${d.optInt("ramUsedMb")}/${d.optInt("ramTotalMb")} MB\n")
                    append("CodeSO: ${s.optString("codeSoPath")} | Shaders: ${s.optLong("shaderBytes")} B\n")
                    append("hasXex=${s.optBoolean("hasXex")} hasIso=${s.optBoolean("hasIso")} hasUpdate=${s.optBoolean("hasUpdate")}\n")
                    append("codeError: ${s.optString("codeError").ifEmpty { NativeBridge.codeLoadError }}\n\n")
                } catch (_: Exception) {
                }
                try {
                    append(NativeBridge.nativeReadLogs())
                } catch (e: Exception) {
                    append("nativeReadLogs error: ${e.message}\n")
                }
            } else {
                append("NativeBridge not loaded.\n")
            }
            // Append recent own-PID logcat lines for any linker/Vulkan/Abort messages
            try {
                val proc = Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-t", "120", "--pid=${android.os.Process.myPid()}"))
                val out = proc.inputStream.bufferedReader().readText()
                if (out.isNotBlank()) {
                    append("\n=== LOGCAT (tail) ===\n")
                    append(out.takeLast(12000))
                }
            } catch (_: Exception) {
            }
        }
    }

    private fun copyAndShowLog() {
        val report = buildFullLogReport()
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
        cm?.setPrimaryClip(ClipData.newPlainText("TheDarkness Log", report))
        Toast.makeText(this, "Лог скопирован в буфер обмена (${report.length} симв.)", Toast.LENGTH_LONG).show()

        val preview = if (report.length > 4000) "...\n" + report.takeLast(4000) else report
        val tv = TextView(this).apply {
            text = preview
            typeface = Typeface.MONOSPACE
            textSize = 10f
            setTextColor(Color.parseColor("#DDDDEA"))
            setPadding(dp(14), dp(10), dp(14), dp(10))
            setTextIsSelectable(true)
        }
        val scroll = ScrollView(this).apply { addView(tv) }
        AlertDialog.Builder(this)
            .setTitle("Log (скопирован!)")
            .setView(scroll)
            .setPositiveButton("OK", null)
            .show()
    }

    private fun makeCard(bg: String = "#14141B", border: String = "#2A2A38"): LinearLayout {
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = roundBg(bg, border, 12)
            setPadding(dp(14), dp(12), dp(14), dp(12))
        }
    }

    private fun sectionTitle(text: String) = TextView(this).apply {
        this.text = text
        textSize = 14f
        typeface = Typeface.DEFAULT_BOLD
        setTextColor(Color.parseColor("#E8A838"))
        setPadding(0, 0, 0, dp(6))
    }

    private fun makePill(text: String, bgHex: String) = TextView(this).apply {
        this.text = text
        textSize = 11f
        typeface = Typeface.DEFAULT_BOLD
        setTextColor(Color.WHITE)
        background = roundBg(bgHex, "#44445A", 20)
        setPadding(dp(10), dp(4), dp(10), dp(4))
    }

    private fun makeSliderRow(
        label: String, initial: Int, min: Int, max: Int, suffix: String, onChanged: (Int) -> Unit
    ): LinearLayout {
        val wrap = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, dp(2), 0, dp(4))
        }
        val header = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        val title = TextView(this).apply {
            text = label
            textSize = 12.5f
            setTextColor(Color.parseColor("#DDDDEA"))
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        val valText = TextView(this).apply {
            text = "$initial$suffix"
            textSize = 12.5f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(Color.parseColor("#E8A838"))
        }
        header.addView(title)
        header.addView(valText)
        val bar = SeekBar(this).apply {
            this.max = max - min
            progress = (initial - min).coerceIn(0, max - min)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                    val v = min + p
                    valText.text = "$v$suffix"
                    if (fromUser) onChanged(v)
                }
                override fun onStartTrackingTouch(sb: SeekBar?) {}
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        wrap.addView(header)
        wrap.addView(bar)
        return wrap
    }

    private fun makeSwitchRow(label: String, initial: Boolean, onChanged: (Boolean) -> Unit): Switch {
        return Switch(this).apply {
            text = label
            isChecked = initial
            textSize = 12.5f
            setTextColor(Color.parseColor("#DDDDEA"))
            setPadding(0, dp(3), 0, dp(3))
            setOnCheckedChangeListener { _, checked -> onChanged(checked) }
        }
    }

    private fun roundBg(fillHex: String, strokeHex: String, radiusDp: Int): GradientDrawable {
        return GradientDrawable().apply {
            shape = GradientDrawable.RECTANGLE
            cornerRadius = dp(radiusDp).toFloat()
            setColor(Color.parseColor(fillHex))
            setStroke(dp(1), Color.parseColor(strokeHex))
        }
    }

    private fun spaceV(v: Int) = View(this).apply { layoutParams = LinearLayout.LayoutParams(1, dp(v)) }
    private fun spaceH(v: Int) = View(this).apply { layoutParams = LinearLayout.LayoutParams(dp(v), 1) }
    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()
}
