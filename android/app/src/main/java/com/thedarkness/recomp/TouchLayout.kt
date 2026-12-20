package com.thedarkness.recomp

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

// Xbox 360 XINPUT_GAMEPAD button masks (exact match to sdk/runtime/core/input.h)
object PadMask {
    const val DPAD_UP = 0x0001
    const val DPAD_DOWN = 0x0002
    const val DPAD_LEFT = 0x0004
    const val DPAD_RIGHT = 0x0008
    const val START = 0x0010
    const val BACK = 0x0020
    const val LS = 0x0040
    const val RS = 0x0080
    const val LB = 0x0100
    const val RB = 0x0200
    const val A = 0x1000
    const val B = 0x2000
    const val X = 0x4000
    const val Y = 0x8000
}

enum class ControlKind(val id: String) {
    LEFT_STICK("left_stick"),
    DPAD("dpad"),
    BUTTON("button"),
    TRIGGER_LT("lt"),
    TRIGGER_RT("rt");

    companion object {
        fun fromId(id: String): ControlKind = values().firstOrNull { it.id == id } ?: BUTTON
    }
}

enum class VisualStyle(val id: Int, val label: String) {
    CLASSIC(0, "Classic"),
    TACTICAL(1, "Tactical"),
    MINIMAL(2, "Minimal");

    companion object {
        fun fromId(id: Int): VisualStyle = values().firstOrNull { it.id == id } ?: TACTICAL
    }
}

data class ControlElement(
    val id: String,
    val label: String,
    val kind: ControlKind,
    val mask: Int,
    var x: Float,              // Normalized screen center X [0..1]
    var y: Float,              // Normalized screen center Y [0..1]
    var scale: Float = 1.0f,   // [0.5 .. 2.2]
    var opacity: Float = 0.72f,// [0.1 .. 1.0]
    var visible: Boolean = true,
    var toggleMode: Boolean = false,
    var floatingStick: Boolean = true,
    var accentColor: Int = 0xFFD12F2F.toInt()
) {
    fun copyElement(): ControlElement = copy()
}

data class TouchLayout(
    var name: String,
    var style: Int = VisualStyle.TACTICAL.id,
    var elements: MutableList<ControlElement>
) {
    fun deepCopy(): TouchLayout = TouchLayout(
        name = name,
        style = style,
        elements = elements.map { it.copyElement() }.toMutableList()
    )

    fun toJson(): JSONObject {
        val obj = JSONObject()
        obj.put("name", name)
        obj.put("style", style)
        val arr = JSONArray()
        for (e in elements) {
            arr.put(JSONObject().apply {
                put("id", e.id)
                put("label", e.label)
                put("kind", e.kind.id)
                put("mask", e.mask)
                put("x", e.x.toDouble())
                put("y", e.y.toDouble())
                put("scale", e.scale.toDouble())
                put("opacity", e.opacity.toDouble())
                put("visible", e.visible)
                put("toggleMode", e.toggleMode)
                put("floatingStick", e.floatingStick)
                put("accentColor", e.accentColor)
            })
        }
        obj.put("elements", arr)
        return obj
    }

    fun toJsonString(): String = toJson().toString(2)

    companion object {
        fun fromJson(obj: JSONObject): TouchLayout {
            val name = obj.optString("name", "Custom")
            val style = obj.optInt("style", VisualStyle.TACTICAL.id)
            val arr = obj.optJSONArray("elements") ?: JSONArray()
            val list = mutableListOf<ControlElement>()
            for (i in 0 until arr.length()) {
                val e = arr.getJSONObject(i)
                list.add(
                    ControlElement(
                        id = e.getString("id"),
                        label = e.optString("label", e.getString("id")),
                        kind = ControlKind.fromId(e.optString("kind", "button")),
                        mask = e.optInt("mask", 0),
                        x = e.optDouble("x", 0.5).toFloat().coerceIn(0.03f, 0.97f),
                        y = e.optDouble("y", 0.5).toFloat().coerceIn(0.05f, 0.95f),
                        scale = e.optDouble("scale", 1.0).toFloat().coerceIn(0.5f, 2.2f),
                        opacity = e.optDouble("opacity", 0.72).toFloat().coerceIn(0.1f, 1.0f),
                        visible = e.optBoolean("visible", true),
                        toggleMode = e.optBoolean("toggleMode", false),
                        floatingStick = e.optBoolean("floatingStick", true),
                        accentColor = e.optInt("accentColor", 0xFFD12F2F.toInt())
                    )
                )
            }
            return TouchLayout(name, style, list)
        }

        fun fromJsonString(json: String): TouchLayout = fromJson(JSONObject(json))

        private const val COL_RED = 0xFFD12F2F.toInt()
        private const val COL_AMBER = 0xFFE8A838.toInt()
        private const val COL_GREEN = 0xFF2EB872.toInt()
        private const val COL_BLUE = 0xFF4287F5.toInt()
        private const val COL_WHITE = 0xFFE0E0EA.toInt()
        private const val COL_PURPLE = 0xFF9B59B6.toInt()

        fun defaultFps(): TouchLayout = TouchLayout(
            name = "Default FPS",
            style = VisualStyle.TACTICAL.id,
            elements = mutableListOf(
                ControlElement("ls_stick", "MOVE", ControlKind.LEFT_STICK, 0, 0.15f, 0.68f, 1.15f, 0.68f, floatingStick = true, accentColor = COL_WHITE),
                ControlElement("dpad", "DPAD", ControlKind.DPAD, 0, 0.12f, 0.34f, 0.92f, 0.62f, accentColor = COL_WHITE),
                ControlElement("btn_rt", "FIRE", ControlKind.TRIGGER_RT, 0, 0.87f, 0.56f, 1.28f, 0.82f, accentColor = COL_RED),
                ControlElement("btn_lt", "AIM", ControlKind.TRIGGER_LT, 0, 0.76f, 0.60f, 1.02f, 0.76f, toggleMode = false, accentColor = COL_AMBER),
                ControlElement("btn_a", "A", ControlKind.BUTTON, PadMask.A, 0.86f, 0.82f, 0.95f, 0.78f, accentColor = COL_GREEN),
                ControlElement("btn_b", "B", ControlKind.BUTTON, PadMask.B, 0.94f, 0.73f, 0.90f, 0.75f, accentColor = COL_RED),
                ControlElement("btn_x", "X", ControlKind.BUTTON, PadMask.X, 0.78f, 0.80f, 0.92f, 0.76f, accentColor = COL_BLUE),
                ControlElement("btn_y", "Y", ControlKind.BUTTON, PadMask.Y, 0.86f, 0.35f, 0.88f, 0.74f, accentColor = COL_AMBER),
                ControlElement("btn_lb", "LB", ControlKind.BUTTON, PadMask.LB, 0.25f, 0.16f, 0.88f, 0.70f, accentColor = COL_PURPLE),
                ControlElement("btn_rb", "RB", ControlKind.BUTTON, PadMask.RB, 0.74f, 0.16f, 0.88f, 0.70f, accentColor = COL_PURPLE),
                ControlElement("btn_ls", "RUN", ControlKind.BUTTON, PadMask.LS, 0.08f, 0.86f, 0.78f, 0.66f, toggleMode = true, accentColor = COL_WHITE),
                ControlElement("btn_rs", "MEL", ControlKind.BUTTON, PadMask.RS, 0.70f, 0.82f, 0.82f, 0.70f, accentColor = COL_RED),
                ControlElement("btn_back", "MAP", ControlKind.BUTTON, PadMask.BACK, 0.43f, 0.09f, 0.72f, 0.58f, accentColor = COL_WHITE),
                ControlElement("btn_start", "MENU", ControlKind.BUTTON, PadMask.START, 0.57f, 0.09f, 0.72f, 0.58f, accentColor = COL_WHITE)
            )
        )

        fun fourFingerClaw(): TouchLayout = TouchLayout(
            name = "4-Finger Claw",
            style = VisualStyle.TACTICAL.id,
            elements = defaultFps().elements.map { e ->
                when (e.id) {
                    "btn_rt" -> e.copy(x = 0.17f, y = 0.18f, scale = 1.18f, opacity = 0.82f)
                    "btn_lt" -> e.copy(x = 0.83f, y = 0.18f, scale = 1.12f, opacity = 0.82f)
                    "btn_lb" -> e.copy(x = 0.27f, y = 0.16f, scale = 0.86f)
                    "btn_rb" -> e.copy(x = 0.72f, y = 0.16f, scale = 0.86f)
                    "btn_a" -> e.copy(x = 0.88f, y = 0.76f, scale = 1.05f)
                    "btn_b" -> e.copy(x = 0.94f, y = 0.60f, scale = 0.95f)
                    "btn_x" -> e.copy(x = 0.80f, y = 0.78f, scale = 0.95f)
                    "btn_y" -> e.copy(x = 0.87f, y = 0.52f, scale = 0.92f)
                    "btn_rs" -> e.copy(x = 0.73f, y = 0.66f, scale = 0.92f)
                    else -> e
                }
            }.toMutableList()
        )

        fun leftHanded(): TouchLayout = TouchLayout(
            name = "Left-Handed",
            style = VisualStyle.TACTICAL.id,
            elements = defaultFps().elements.map { e ->
                e.copy(x = (1.0f - e.x).coerceIn(0.04f, 0.96f))
            }.toMutableList()
        )

        fun minimal(): TouchLayout = TouchLayout(
            name = "Minimal",
            style = VisualStyle.MINIMAL.id,
            elements = defaultFps().elements.map { e ->
                val hide = e.id == "dpad" || e.id == "btn_back"
                e.copy(opacity = 0.48f, visible = !hide)
            }.toMutableList()
        )

        fun builtInPresets(): List<TouchLayout> = listOf(
            defaultFps(),
            fourFingerClaw(),
            leftHanded(),
            minimal()
        )
    }
}

class TouchLayoutStore(private val context: Context) {
    private val file: File
        get() = File(context.filesDir, "touch_layouts.json")

    fun loadAll(): MutableList<TouchLayout> {
        if (!file.exists()) {
            return TouchLayout.builtInPresets().toMutableList()
        }
        return try {
            val arr = JSONArray(file.readText())
            val out = mutableListOf<TouchLayout>()
            for (i in 0 until arr.length()) {
                out.add(TouchLayout.fromJson(arr.getJSONObject(i)))
            }
            if (out.isEmpty()) TouchLayout.builtInPresets().toMutableList() else out
        } catch (_: Exception) {
            TouchLayout.builtInPresets().toMutableList()
        }
    }

    fun saveAll(layouts: List<TouchLayout>) {
        val arr = JSONArray()
        layouts.forEach { arr.put(it.toJson()) }
        file.writeText(arr.toString(2))
    }

    fun loadByName(name: String): TouchLayout {
        val all = loadAll()
        return all.firstOrNull { it.name == name } ?: all.first()
    }

    fun upsert(layout: TouchLayout) {
        val all = loadAll()
        val idx = all.indexOfFirst { it.name == layout.name }
        if (idx >= 0) all[idx] = layout.deepCopy() else all.add(layout.deepCopy())
        saveAll(all)
    }
}
