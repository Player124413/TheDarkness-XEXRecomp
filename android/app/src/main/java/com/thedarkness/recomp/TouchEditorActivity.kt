package com.thedarkness.recomp

import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import java.util.ArrayDeque

class TouchEditorActivity : AppCompatActivity(), TouchControlsView.SelectionListener {

    private lateinit var store: TouchLayoutStore
    private lateinit var settingsStore: SettingsStore
    private lateinit var settings: AppSettings
    private lateinit var touchView: TouchControlsView
    private lateinit var inspectorBar: LinearLayout
    private lateinit var selectedLabel: TextView
    private lateinit var scaleBar: SeekBar
    private lateinit var opacityBar: SeekBar
    private lateinit var visibleSwitch: Switch
    private lateinit var toggleSwitch: Switch
    private lateinit var floatingSwitch: Switch
    private lateinit var styleBtn: Button
    private lateinit var gridBtn: Button

    private val undoStack = ArrayDeque<TouchLayout>()
    private var suppressUi = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        store = TouchLayoutStore(this)
        settingsStore = SettingsStore(this)
        settings = settingsStore.load()

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.parseColor("#0D0D14"))
        }

        // Background hint text
        val hint = TextView(this).apply {
            text = getString(R.string.editor_hint)
            setTextColor(0x88FFFFFF.toInt())
            textSize = 13f
            gravity = Gravity.CENTER
        }
        root.addView(hint, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER
        ))

        // Interactive Touch View in Edit Mode
        touchView = TouchControlsView(this).apply {
            layout = store.loadByName(settings.activeLayoutName).deepCopy()
            editMode = true
            snapToGrid = true
            selectionListener = this@TouchEditorActivity
        }
        root.addView(touchView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        // Top toolbar
        val topBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(0xCC12121A.toInt())
            setPadding(dp(10), dp(6), dp(10), dp(6))
        }
        topBar.addView(makeChipBtn("Preset: ${touchView.layout.name}") { btn ->
            val presets = TouchLayout.builtInPresets()
            val names = presets.map { it.name }.toTypedArray()
            AlertDialog.Builder(this)
                .setTitle("Select Preset")
                .setItems(names) { _, which ->
                    pushUndo()
                    touchView.layout = presets[which].deepCopy()
                    btn.text = "Preset: ${touchView.layout.name}"
                    onElementSelected(null)
                }
                .show()
        })
        topBar.addView(space(6))
        topBar.addView(makeChipBtn(getString(R.string.editor_undo)) {
            if (undoStack.isNotEmpty()) {
                touchView.layout = undoStack.pop()
                onElementSelected(touchView.selectedElement())
            }
        })
        topBar.addView(space(6))
        gridBtn = makeChipBtn("${getString(R.string.editor_grid)}: ON") {
            touchView.snapToGrid = !touchView.snapToGrid
            gridBtn.text = "${getString(R.string.editor_grid)}: ${if (touchView.snapToGrid) "ON" else "OFF"}"
        }
        topBar.addView(gridBtn)
        topBar.addView(space(6))
        styleBtn = makeChipBtn("${getString(R.string.editor_style)}: ${VisualStyle.fromId(touchView.layout.style).label}") {
            pushUndo()
            val next = (touchView.layout.style + 1) % VisualStyle.values().size
            touchView.layout.style = next
            styleBtn.text = "${getString(R.string.editor_style)}: ${VisualStyle.fromId(next).label}"
            touchView.invalidate()
        }
        topBar.addView(styleBtn)
        topBar.addView(space(6))
        topBar.addView(makeChipBtn(getString(R.string.editor_export)) {
            val clip = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clip.setPrimaryClip(ClipData.newPlainText("touch_layout", touchView.layout.toJsonString()))
            Toast.makeText(this, "Layout JSON copied to clipboard", Toast.LENGTH_SHORT).show()
        })
        topBar.addView(space(6))
        topBar.addView(makeChipBtn(getString(R.string.editor_import)) {
            val input = EditText(this).apply {
                setHint("Paste layout JSON...")
                setTextColor(Color.WHITE)
                minLines = 4
            }
            AlertDialog.Builder(this)
                .setTitle(getString(R.string.editor_import))
                .setView(input)
                .setPositiveButton("Import") { _, _ ->
                    try {
                        pushUndo()
                        val imported = TouchLayout.fromJsonString(input.text.toString())
                        touchView.layout = imported
                        onElementSelected(null)
                        Toast.makeText(this, "Imported '${imported.name}'", Toast.LENGTH_SHORT).show()
                    } catch (e: Exception) {
                        Toast.makeText(this, "Invalid JSON: ${e.message}", Toast.LENGTH_LONG).show()
                    }
                }
                .setNegativeButton("Cancel", null)
                .show()
        })
        topBar.addView(space(6))
        topBar.addView(makeChipBtn(getString(R.string.editor_reset)) {
            pushUndo()
            touchView.layout = TouchLayout.defaultFps()
            onElementSelected(null)
        })
        topBar.addView(space(10))
        topBar.addView(Button(this).apply {
            text = getString(R.string.editor_save)
            setBackgroundColor(Color.parseColor("#D12F2F"))
            setTextColor(Color.WHITE)
            setPadding(dp(16), dp(4), dp(16), dp(4))
            setOnClickListener {
                store.upsert(touchView.layout)
                settings.activeLayoutName = touchView.layout.name
                settingsStore.save(settings)
                Toast.makeText(this@TouchEditorActivity, "Saved '${touchView.layout.name}'", Toast.LENGTH_SHORT).show()
                setResult(RESULT_OK)
                finish()
            }
        })

        root.addView(topBar, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.TOP or Gravity.CENTER_HORIZONTAL
        ))

        // Bottom inspector bar for selected control
        inspectorBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(0xDD14141E.toInt())
            setPadding(dp(14), dp(8), dp(14), dp(8))
            visibility = View.GONE
        }
        selectedLabel = TextView(this).apply {
            setTextColor(Color.parseColor("#E8A838"))
            textSize = 14f
            setPadding(0, 0, dp(12), 0)
        }
        inspectorBar.addView(selectedLabel)

        inspectorBar.addView(makeLabel(getString(R.string.editor_scale)))
        scaleBar = SeekBar(this).apply {
            max = 170 // 0.50 .. 2.20
            layoutParams = LinearLayout.LayoutParams(dp(110), LinearLayout.LayoutParams.WRAP_CONTENT)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                    if (suppressUi || !fromUser) return
                    val el = touchView.selectedElement() ?: return
                    el.scale = 0.5f + p / 100f
                    touchView.invalidate()
                }
                override fun onStartTrackingTouch(sb: SeekBar?) { pushUndo() }
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        inspectorBar.addView(scaleBar)

        inspectorBar.addView(makeLabel("  ${getString(R.string.editor_opacity)}"))
        opacityBar = SeekBar(this).apply {
            max = 90 // 0.10 .. 1.00
            layoutParams = LinearLayout.LayoutParams(dp(100), LinearLayout.LayoutParams.WRAP_CONTENT)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                    if (suppressUi || !fromUser) return
                    val el = touchView.selectedElement() ?: return
                    el.opacity = 0.10f + p / 100f
                    touchView.invalidate()
                }
                override fun onStartTrackingTouch(sb: SeekBar?) { pushUndo() }
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        inspectorBar.addView(opacityBar)

        visibleSwitch = Switch(this).apply {
            text = getString(R.string.editor_visible)
            setTextColor(Color.WHITE)
            setPadding(dp(10), 0, 0, 0)
            setOnCheckedChangeListener { _, checked ->
                if (suppressUi) return@setOnCheckedChangeListener
                pushUndo()
                touchView.selectedElement()?.visible = checked
                touchView.invalidate()
            }
        }
        inspectorBar.addView(visibleSwitch)

        toggleSwitch = Switch(this).apply {
            text = getString(R.string.editor_toggle_mode)
            setTextColor(Color.WHITE)
            setPadding(dp(10), 0, 0, 0)
            setOnCheckedChangeListener { _, checked ->
                if (suppressUi) return@setOnCheckedChangeListener
                pushUndo()
                touchView.selectedElement()?.toggleMode = checked
                touchView.invalidate()
            }
        }
        inspectorBar.addView(toggleSwitch)

        floatingSwitch = Switch(this).apply {
            text = getString(R.string.editor_floating_stick)
            setTextColor(Color.WHITE)
            setPadding(dp(10), 0, 0, 0)
            setOnCheckedChangeListener { _, checked ->
                if (suppressUi) return@setOnCheckedChangeListener
                pushUndo()
                touchView.selectedElement()?.floatingStick = checked
                touchView.invalidate()
            }
        }
        inspectorBar.addView(floatingSwitch)

        root.addView(inspectorBar, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
        ).apply { bottomMargin = dp(10) })

        setContentView(root)
        enableImmersive()
    }

    override fun onElementSelected(element: ControlElement?) {
        if (element == null) {
            inspectorBar.visibility = View.GONE
            return
        }
        suppressUi = true
        inspectorBar.visibility = View.VISIBLE
        selectedLabel.text = element.label
        scaleBar.progress = ((element.scale - 0.5f) * 100f).toInt().coerceIn(0, 170)
        opacityBar.progress = ((element.opacity - 0.10f) * 100f).toInt().coerceIn(0, 90)
        visibleSwitch.isChecked = element.visible
        toggleSwitch.visibility = if (element.kind == ControlKind.BUTTON || element.kind == ControlKind.TRIGGER_LT || element.kind == ControlKind.TRIGGER_RT) View.VISIBLE else View.GONE
        toggleSwitch.isChecked = element.toggleMode
        floatingSwitch.visibility = if (element.kind == ControlKind.LEFT_STICK) View.VISIBLE else View.GONE
        floatingSwitch.isChecked = element.floatingStick
        suppressUi = false
    }

    override fun onLayoutMutated() {
        // Keep undo history snappy when dragging
    }

    private fun pushUndo() {
        if (undoStack.size >= 25) undoStack.removeLast()
        undoStack.push(touchView.layout.deepCopy())
    }

    private fun makeChipBtn(label: String, onClick: (Button) -> Unit): Button {
        return Button(this).apply {
            text = label
            textSize = 11.5f
            isAllCaps = false
            setBackgroundColor(Color.parseColor("#232332"))
            setTextColor(Color.WHITE)
            setPadding(dp(10), dp(4), dp(10), dp(4))
            minHeight = 0
            minimumHeight = 0
            setOnClickListener { onClick(this) }
        }
    }

    private fun makeLabel(t: String) = TextView(this).apply {
        text = t
        setTextColor(0xCCFFFFFF.toInt())
        textSize = 12f
        setPadding(dp(4), 0, dp(4), 0)
    }

    private fun space(dpVal: Int) = View(this).apply {
        layoutParams = LinearLayout.LayoutParams(dp(dpVal), 1)
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun enableImmersive() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.let {
                it.hide(WindowInsets.Type.statusBars() or WindowInsets.Type.navigationBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                    View.SYSTEM_UI_FLAG_FULLSCREEN or
                    View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                )
        }
    }
}
