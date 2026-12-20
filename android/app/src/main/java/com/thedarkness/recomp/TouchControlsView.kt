package com.thedarkness.recomp

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.RectF
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

class TouchControlsView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : View(context, attrs) {

    interface SelectionListener {
        fun onElementSelected(element: ControlElement?)
        fun onLayoutMutated()
    }

    var layout: TouchLayout = TouchLayout.defaultFps()
        set(value) {
            field = value
            invalidate()
        }

    var editMode: Boolean = false
        set(value) {
            field = value
            selectedId = null
            invalidate()
        }

    var snapToGrid: Boolean = true
        set(value) {
            field = value
            invalidate()
        }

    var hapticsEnabled: Boolean = true
    var selectionListener: SelectionListener? = null
    var selectedId: String? = null
        private set

    // Active gameplay state
    private val pointerElement = HashMap<Int, String>()
    private var lookPointerId: Int = -1
    private var lastLookX = 0f
    private var lastLookY = 0f

    private var stickPointerId: Int = -1
    private var stickOriginX = 0f
    private var stickOriginY = 0f
    private var stickKnobX = 0f
    private var stickKnobY = 0f
    private var stickOutX = 0f
    private var stickOutY = 0f

    private var dpadPointerId: Int = -1
    private var dpadMask = 0

    private val pressedIds = HashSet<String>()
    private val toggledIds = HashSet<String>()

    // Editor drag state
    private var draggingId: String? = null
    private var dragOffsetX = 0f
    private var dragOffsetY = 0f
    private var snapGuideX: Float? = null
    private var snapGuideY: Float? = null

    private val scaleDetector = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(detector: ScaleGestureDetector): Boolean {
            if (!editMode) return false
            val el = selectedElement() ?: return false
            el.scale = (el.scale * detector.scaleFactor).coerceIn(0.5f, 2.2f)
            selectionListener?.onElementSelected(el)
            selectionListener?.onLayoutMutated()
            invalidate()
            return true
        }
    })

    // Reusable paints (zero allocations inside onDraw!)
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val glowPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textAlign = Paint.Align.CENTER
        isFakeBoldText = true
    }
    private val gridPaint = Paint().apply {
        color = 0x26FFFFFF
        strokeWidth = 1.2f
    }
    private val guidePaint = Paint().apply {
        color = 0xCCB838FF.toInt()
        strokeWidth = 2.5f
        pathEffect = DashPathEffect(floatArrayOf(12f, 8f), 0f)
    }
    private val selectPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        color = 0xFFE8A838.toInt()
        strokeWidth = 4.5f
        pathEffect = DashPathEffect(floatArrayOf(14f, 8f), 0f)
    }
    private val tmpRect = RectF()

    private val density = resources.displayMetrics.density

    fun selectedElement(): ControlElement? = layout.elements.firstOrNull { it.id == selectedId }

    private fun baseRadiusPx(el: ControlElement): Float {
        val baseDp = when (el.kind) {
            ControlKind.LEFT_STICK -> 52f
            ControlKind.DPAD -> 48f
            ControlKind.TRIGGER_RT -> 34f
            ControlKind.TRIGGER_LT -> 30f
            ControlKind.BUTTON -> 26f
        }
        return baseDp * density * el.scale
    }

    private fun centerX(el: ControlElement): Float = el.x * width
    private fun centerY(el: ControlElement): Float = el.y * height

    private fun hitTest(x: Float, y: Float): ControlElement? {
        var best: ControlElement? = null
        var bestDist = Float.MAX_VALUE
        for (el in layout.elements) {
            if (!editMode && !el.visible) continue
            val r = baseRadiusPx(el) * if (el.kind == ControlKind.LEFT_STICK) 1.35f else 1.2f
            val d = hypot(x - centerX(el), y - centerY(el))
            if (d <= r && d < bestDist) {
                bestDist = d
                best = el
            }
        }
        return best
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (width == 0 || height == 0) return

        if (editMode && snapToGrid) {
            drawEditorGrid(canvas)
        }

        val style = VisualStyle.fromId(layout.style)
        for (el in layout.elements) {
            if (!editMode && !el.visible) continue
            val cx = centerX(el)
            val cy = centerY(el)
            val r = baseRadiusPx(el)
            val active = pressedIds.contains(el.id) || toggledIds.contains(el.id)
            val alphaMult = if (!el.visible && editMode) 0.28f else el.opacity

            when (el.kind) {
                ControlKind.LEFT_STICK -> drawLeftStick(canvas, el, cx, cy, r, alphaMult, style)
                ControlKind.DPAD -> drawDpad(canvas, el, cx, cy, r, alphaMult, style)
                ControlKind.BUTTON, ControlKind.TRIGGER_LT, ControlKind.TRIGGER_RT ->
                    drawButton(canvas, el, cx, cy, r, alphaMult, active, style)
            }

            if (editMode && el.id == selectedId) {
                canvas.drawCircle(cx, cy, r + 9f * density, selectPaint)
            }
        }

        if (editMode) {
            snapGuideX?.let { canvas.drawLine(it * width, 0f, it * width, height.toFloat(), guidePaint) }
            snapGuideY?.let { canvas.drawLine(0f, it * height, width.toFloat(), it * height, guidePaint) }
        }
    }

    private fun drawEditorGrid(canvas: Canvas) {
        val cols = 16
        val rows = 9
        for (i in 1 until cols) {
            val x = width * i / cols.toFloat()
            gridPaint.color = if (i == cols / 2) 0x55E8A838 else 0x20FFFFFF
            canvas.drawLine(x, 0f, x, height.toFloat(), gridPaint)
        }
        for (j in 1 until rows) {
            val y = height * j / rows.toFloat()
            gridPaint.color = if (j == rows / 2) 0x55E8A838 else 0x20FFFFFF
            canvas.drawLine(0f, y, width.toFloat(), y, gridPaint)
        }
    }

    private fun withAlpha(color: Int, alpha: Float): Int {
        val a = (alpha.coerceIn(0f, 1f) * 255f).roundToInt()
        return Color.argb(a, Color.red(color), Color.green(color), Color.blue(color))
    }

    private fun drawLeftStick(
        canvas: Canvas, el: ControlElement, cx: Float, cy: Float, r: Float,
        alpha: Float, style: VisualStyle
    ) {
        val drawX = if (!editMode && stickPointerId != -1 && el.floatingStick) stickOriginX else cx
        val drawY = if (!editMode && stickPointerId != -1 && el.floatingStick) stickOriginY else cy
        val knobX = if (!editMode && stickPointerId != -1) stickKnobX else drawX
        val knobY = if (!editMode && stickPointerId != -1) stickKnobY else drawY

        // Outer base
        fillPaint.color = withAlpha(0xFF0E0E14.toInt(), if (style == VisualStyle.MINIMAL) alpha * 0.25f else alpha * 0.58f)
        canvas.drawCircle(drawX, drawY, r, fillPaint)

        strokePaint.color = withAlpha(el.accentColor, alpha * 0.85f)
        strokePaint.strokeWidth = (if (style == VisualStyle.MINIMAL) 1.8f else 2.6f) * density
        canvas.drawCircle(drawX, drawY, r, strokePaint)

        // Sprint outer threshold ring
        if (style == VisualStyle.TACTICAL) {
            strokePaint.color = withAlpha(0xFFE8A838.toInt(), alpha * 0.40f)
            strokePaint.strokeWidth = 1.2f * density
            canvas.drawCircle(drawX, drawY, r * 0.82f, strokePaint)
        }

        // Thumb knob
        val kr = r * 0.42f
        fillPaint.color = withAlpha(
            if (stickPointerId != -1) el.accentColor else 0xFF2B2B38.toInt(),
            alpha * 0.90f
        )
        canvas.drawCircle(knobX, knobY, kr, fillPaint)
        strokePaint.color = withAlpha(Color.WHITE, alpha * 0.85f)
        strokePaint.strokeWidth = 2f * density
        canvas.drawCircle(knobX, knobY, kr, strokePaint)
    }

    private fun drawDpad(
        canvas: Canvas, el: ControlElement, cx: Float, cy: Float, r: Float,
        alpha: Float, style: VisualStyle
    ) {
        val arm = r * 0.42f
        val dirs = listOf(
            Triple(0f, -r * 0.62f, PadMask.DPAD_UP),
            Triple(0f, r * 0.62f, PadMask.DPAD_DOWN),
            Triple(-r * 0.62f, 0f, PadMask.DPAD_LEFT),
            Triple(r * 0.62f, 0f, PadMask.DPAD_RIGHT)
        )
        for ((dx, dy, bit) in dirs) {
            val active = (dpadMask and bit) != 0
            tmpRect.set(cx + dx - arm * 0.7f, cy + dy - arm * 0.7f, cx + dx + arm * 0.7f, cy + dy + arm * 0.7f)
            fillPaint.color = withAlpha(
                if (active) el.accentColor else 0xFF14141E.toInt(),
                if (style == VisualStyle.MINIMAL && !active) alpha * 0.30f else alpha * 0.72f
            )
            canvas.drawRoundRect(tmpRect, 8f * density, 8f * density, fillPaint)
            strokePaint.color = withAlpha(if (active) Color.WHITE else el.accentColor, alpha * 0.8f)
            strokePaint.strokeWidth = 1.8f * density
            canvas.drawRoundRect(tmpRect, 8f * density, 8f * density, strokePaint)
        }
    }

    private fun drawButton(
        canvas: Canvas, el: ControlElement, cx: Float, cy: Float, r: Float,
        alpha: Float, active: Boolean, style: VisualStyle
    ) {
        val drawR = if (active) r * 0.92f else r
        if (active) {
            glowPaint.color = withAlpha(el.accentColor, 0.55f)
            glowPaint.strokeWidth = 6f * density
            canvas.drawCircle(cx, cy, drawR + 4f * density, glowPaint)
        }

        val bgAlpha = when {
            active -> min(1f, alpha + 0.25f)
            style == VisualStyle.MINIMAL -> alpha * 0.22f
            else -> alpha * 0.62f
        }
        fillPaint.color = withAlpha(if (active) el.accentColor else 0xFF11111A.toInt(), bgAlpha)
        canvas.drawCircle(cx, cy, drawR, fillPaint)

        strokePaint.color = withAlpha(if (active) Color.WHITE else el.accentColor, alpha * 0.95f)
        strokePaint.strokeWidth = (if (el.kind == ControlKind.TRIGGER_RT) 3.2f else 2.2f) * density
        canvas.drawCircle(cx, cy, drawR, strokePaint)

        // Tactical crosshair notch for FIRE/AIM buttons
        if (style == VisualStyle.TACTICAL && (el.kind == ControlKind.TRIGGER_RT || el.kind == ControlKind.TRIGGER_LT)) {
            strokePaint.color = withAlpha(Color.WHITE, alpha * 0.45f)
            strokePaint.strokeWidth = 1.4f * density
            canvas.drawCircle(cx, cy, drawR * 0.78f, strokePaint)
        }

        // Toggle indicator dot
        if (el.toggleMode) {
            fillPaint.color = withAlpha(if (toggledIds.contains(el.id)) 0xFF2EB872.toInt() else 0xFFE8A838.toInt(), alpha)
            canvas.drawCircle(cx, cy - drawR * 0.62f, 3.2f * density, fillPaint)
        }

        // Crisp label
        textPaint.textSize = (when {
            el.label.length >= 4 -> 10.5f
            el.label.length >= 3 -> 12f
            else -> 15f
        }) * density * el.scale.coerceIn(0.75f, 1.4f)
        textPaint.color = withAlpha(Color.WHITE, min(1f, alpha + 0.22f))
        val textY = cy - (textPaint.descent() + textPaint.ascent()) / 2f
        canvas.drawText(el.label, cx, textY, textPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (editMode) return handleEditTouch(event)
        return handlePlayTouch(event)
    }

    private fun handleEditTouch(event: MotionEvent): Boolean {
        scaleDetector.onTouchEvent(event)
        if (scaleDetector.isInProgress) {
            draggingId = null
            return true
        }
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                val hit = hitTest(event.x, event.y)
                if (hit != null) {
                    selectedId = hit.id
                    draggingId = hit.id
                    dragOffsetX = hit.x * width - event.x
                    dragOffsetY = hit.y * height - event.y
                    selectionListener?.onElementSelected(hit)
                } else {
                    selectedId = null
                    draggingId = null
                    selectionListener?.onElementSelected(null)
                }
                invalidate()
            }
            MotionEvent.ACTION_MOVE -> {
                val id = draggingId ?: return true
                val el = layout.elements.firstOrNull { it.id == id } ?: return true
                var nx = ((event.x + dragOffsetX) / width).coerceIn(0.03f, 0.97f)
                var ny = ((event.y + dragOffsetY) / height).coerceIn(0.05f, 0.95f)
                snapGuideX = null
                snapGuideY = null
                if (snapToGrid) {
                    val stepX = 1f / 32f
                    val stepY = 1f / 18f
                    nx = (nx / stepX).roundToInt() * stepX
                    ny = (ny / stepY).roundToInt() * stepY
                    if (abs(nx - 0.5f) < 0.015f) { nx = 0.5f; snapGuideX = 0.5f }
                    if (abs(ny - 0.5f) < 0.02f) { ny = 0.5f; snapGuideY = 0.5f }
                    // Neighbor alignment guides
                    for (other in layout.elements) {
                        if (other.id == el.id || !other.visible) continue
                        if (abs(nx - other.x) < 0.012f) { nx = other.x; snapGuideX = other.x }
                        if (abs(ny - other.y) < 0.018f) { ny = other.y; snapGuideY = other.y }
                    }
                }
                el.x = nx.coerceIn(0.03f, 0.97f)
                el.y = ny.coerceIn(0.05f, 0.95f)
                selectionListener?.onLayoutMutated()
                invalidate()
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                draggingId = null
                snapGuideX = null
                snapGuideY = null
                invalidate()
            }
        }
        return true
    }

    private fun handlePlayTouch(event: MotionEvent): Boolean {
        val action = event.actionMasked
        val idx = event.actionIndex
        val pid = event.getPointerId(idx)
        val px = event.getX(idx)
        val py = event.getY(idx)

        when (action) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val hit = hitTest(px, py)
                if (hit != null) {
                    when (hit.kind) {
                        ControlKind.LEFT_STICK -> {
                            stickPointerId = pid
                            stickOriginX = if (hit.floatingStick) px else centerX(hit)
                            stickOriginY = if (hit.floatingStick) py else centerY(hit)
                            updateStick(hit, px, py)
                        }
                        ControlKind.DPAD -> {
                            dpadPointerId = pid
                            updateDpad(hit, px, py)
                        }
                        else -> {
                            pointerElement[pid] = hit.id
                            if (hit.toggleMode) {
                                if (!toggledIds.remove(hit.id)) toggledIds.add(hit.id)
                            } else {
                                pressedIds.add(hit.id)
                            }
                            if (hapticsEnabled) NativeBridge.pulseClick()
                        }
                    }
                } else if (px > width * 0.35f && lookPointerId == -1) {
                    // Right half open area = silky FPS swipe-to-aim camera zone
                    lookPointerId = pid
                    lastLookX = px
                    lastLookY = py
                } else if (px <= width * 0.35f && stickPointerId == -1) {
                    // Floating left stick activation anywhere on left third
                    val stickEl = layout.elements.firstOrNull { it.kind == ControlKind.LEFT_STICK && it.visible }
                    if (stickEl != null && stickEl.floatingStick) {
                        stickPointerId = pid
                        stickOriginX = px
                        stickOriginY = py
                        updateStick(stickEl, px, py)
                    }
                }
                pushState()
                invalidate()
            }
            MotionEvent.ACTION_MOVE -> {
                for (i in 0 until event.pointerCount) {
                    val id = event.getPointerId(i)
                    val x = event.getX(i)
                    val y = event.getY(i)
                    when (id) {
                        stickPointerId -> {
                            layout.elements.firstOrNull { it.kind == ControlKind.LEFT_STICK }
                                ?.let { updateStick(it, x, y) }
                        }
                        dpadPointerId -> {
                            layout.elements.firstOrNull { it.kind == ControlKind.DPAD }
                                ?.let { updateDpad(it, x, y) }
                        }
                        lookPointerId -> {
                            val dx = x - lastLookX
                            val dy = y - lastLookY
                            lastLookX = x
                            lastLookY = y
                            if (NativeBridge.loaded && (abs(dx) > 0.01f || abs(dy) > 0.01f)) {
                                NativeBridge.nativeAddTouchLookDelta(dx / density, dy / density)
                            }
                        }
                    }
                }
                pushState()
                invalidate()
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP, MotionEvent.ACTION_CANCEL -> {
                if (action == MotionEvent.ACTION_CANCEL) {
                    pointerElement.clear()
                    pressedIds.clear()
                    stickPointerId = -1
                    stickOutX = 0f
                    stickOutY = 0f
                    dpadPointerId = -1
                    dpadMask = 0
                    lookPointerId = -1
                } else {
                    if (pid == stickPointerId) {
                        stickPointerId = -1
                        stickOutX = 0f
                        stickOutY = 0f
                    }
                    if (pid == dpadPointerId) {
                        dpadPointerId = -1
                        dpadMask = 0
                    }
                    if (pid == lookPointerId) {
                        lookPointerId = -1
                    }
                    pointerElement.remove(pid)?.let { elId ->
                        pressedIds.remove(elId)
                    }
                }
                pushState()
                invalidate()
            }
        }
        return true
    }

    private fun updateStick(el: ControlElement, x: Float, y: Float) {
        val r = baseRadiusPx(el)
        val dx = x - stickOriginX
        val dy = y - stickOriginY
        val dist = hypot(dx, dy)
        val clamped = min(dist, r)
        val angle = atan2(dy, dx)
        stickKnobX = stickOriginX + cos(angle) * clamped
        stickKnobY = stickOriginY + sin(angle) * clamped
        val nx = if (r > 0f) (clamped / r) * cos(angle) else 0f
        val ny = if (r > 0f) -(clamped / r) * sin(angle) else 0f
        // Apply 8% inner deadzone
        val mag = hypot(nx, ny)
        if (mag < 0.08f) {
            stickOutX = 0f
            stickOutY = 0f
        } else {
            val scaled = ((mag - 0.08f) / 0.92f).coerceIn(0f, 1f)
            stickOutX = (nx / mag) * scaled
            stickOutY = (ny / mag) * scaled
        }
    }

    private fun updateDpad(el: ControlElement, x: Float, y: Float) {
        val dx = x - centerX(el)
        val dy = y - centerY(el)
        val r = baseRadiusPx(el) * 0.25f
        var m = 0
        if (dy < -r) m = m or PadMask.DPAD_UP
        if (dy > r) m = m or PadMask.DPAD_DOWN
        if (dx < -r) m = m or PadMask.DPAD_LEFT
        if (dx > r) m = m or PadMask.DPAD_RIGHT
        dpadMask = m
    }

    private fun pushState() {
        if (!NativeBridge.loaded) return
        var buttons = dpadMask
        var lt = 0
        var rt = 0
        for (el in layout.elements) {
            val on = pressedIds.contains(el.id) || toggledIds.contains(el.id)
            if (!on) continue
            when (el.kind) {
                ControlKind.BUTTON -> buttons = buttons or el.mask
                ControlKind.TRIGGER_LT -> lt = 255
                ControlKind.TRIGGER_RT -> rt = 255
                else -> {}
            }
        }
        NativeBridge.nativeSetTouchState(buttons, lt, rt, stickOutX, stickOutY, 0f, 0f)
    }
}
