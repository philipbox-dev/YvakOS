// Касания и клавиатура: тачпад, экран компьютера с увеличением, ввод текста.
package inc.yvak.connect

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.SurfaceTexture
import android.text.InputType
import android.view.HapticFeedbackConstants
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.TextureView
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import android.widget.FrameLayout
import kotlin.math.abs
import kotlin.math.hypot

/** Скан-коды PS/2 (набор 1), 0x100 - расширенные: их понимает ядро. */
object Keys {
    const val ESC = 0x01; const val BACK = 0x0E; const val TAB = 0x0F; const val ENTER = 0x1C; const val CTRL = 0x1D
    const val SHIFT = 0x2A; const val ALT = 0x38; const val WIN = 0x15B; const val DEL = 0x153
    const val UP = 0x148; const val DOWN = 0x150; const val LEFT = 0x14B; const val RIGHT = 0x14D
    const val HOME = 0x147; const val END = 0x14F; const val PGUP = 0x149; const val PGDN = 0x151
    fun f(n: Int) = if (n <= 10) 0x3A + n else 0x57 + n - 11
    private val ROWS = listOf(Triple(0x02, "1234567890-=", "1234567890-="), Triple(0x10, "qwertyuiop[]", "йцукенгшщзхъ"), Triple(0x1E, "asdfghjkl;'`", "фывапролджэё"), Triple(0x2C, "zxcvbnm,./", "ячсмитьбю."))
    fun of(c: Char): Int? {
        val l = c.lowercaseChar()
        if (l == ' ') return 0x39
        for ((base, en, ru) in ROWS) { val i = en.indexOf(l).takeIf { it >= 0 } ?: ru.indexOf(l); if (i >= 0) return base + i }
        return null
    }
}

/** Зажатые на экране Ctrl, Alt, Shift, Win: действуют на одну следующую клавишу. */
class Mods(private val changed: (Set<Int>) -> Unit) {
    private var held = emptySet<Int>()
    fun toggle(k: Int) { held = if (k in held) held - k else held + k; changed(held) }
    fun press(code: Int) {
        val h = held
        h.forEach { Hub.key(it, true) }
        Hub.key(code, true); Hub.key(code, false)
        h.reversed().forEach { Hub.key(it, false) }
        if (h.isNotEmpty()) { held = emptySet(); changed(held) }
    }
    fun type(s: String) {
        val code = if (held.isNotEmpty() && s.length == 1) Keys.of(s[0]) else null
        if (code != null) press(code) else Hub.text(s)
    }
}

/** Невидимое поле: всё набранное сразу уходит на компьютер. */
class TypeView(c: Context, private val mods: Mods) : View(c) {
    private var composing = ""
    init { isFocusable = true; isFocusableInTouchMode = true }
    fun show() { requestFocus(); context.getSystemService(InputMethodManager::class.java).showSoftInput(this, 0) }
    override fun onCheckIsTextEditor() = true

    private fun back(n: Int) = repeat(n) { mods.press(Keys.BACK) }
    /** Слово могли поправить целиком: стираем разошедшийся хвост и дописываем новый. */
    private fun replace(next: String) {
        val same = composing.commonPrefixWith(next).length
        back(composing.codePointCount(same, composing.length))
        if (next.length > same) mods.type(next.substring(same))
        composing = next
    }
    override fun onCreateInputConnection(a: EditorInfo): InputConnection {
        a.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
        a.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_ACTION_NONE or EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
        composing = ""
        return object : BaseInputConnection(this, false) {
            override fun setComposingText(t: CharSequence, p: Int): Boolean { replace(t.toString()); return true }
            override fun commitText(t: CharSequence, p: Int): Boolean { replace(t.toString()); composing = ""; return true }
            override fun finishComposingText(): Boolean { composing = ""; return true }
            override fun deleteSurroundingText(before: Int, after: Int): Boolean { composing = composing.dropLast(before); back(before.coerceAtMost(200)); return true }
            override fun performEditorAction(action: Int): Boolean { mods.press(Keys.ENTER); return true }
            override fun sendKeyEvent(e: KeyEvent): Boolean { if (e.action == KeyEvent.ACTION_DOWN) key(e.keyCode, e); return true }
        }
    }
    override fun onKeyDown(code: Int, e: KeyEvent) = key(code, e) || super.onKeyDown(code, e)
    private fun key(code: Int, e: KeyEvent): Boolean {
        val k = when (code) {
            KeyEvent.KEYCODE_DEL -> Keys.BACK
            KeyEvent.KEYCODE_FORWARD_DEL -> Keys.DEL
            KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> Keys.ENTER
            KeyEvent.KEYCODE_TAB -> Keys.TAB
            KeyEvent.KEYCODE_ESCAPE -> Keys.ESC
            KeyEvent.KEYCODE_DPAD_UP -> Keys.UP
            KeyEvent.KEYCODE_DPAD_DOWN -> Keys.DOWN
            KeyEvent.KEYCODE_DPAD_LEFT -> Keys.LEFT
            KeyEvent.KEYCODE_DPAD_RIGHT -> Keys.RIGHT
            else -> 0
        }
        if (k != 0) { mods.press(k); return true }
        val u = e.unicodeChar
        if (u == 0 || u and 0x80000000.toInt() != 0) return false
        mods.type(String(Character.toChars(u)))
        return true
    }
}

/**
 * Тачпад: палец двигает указатель, тап - щелчок, двумя - правая кнопка, тремя - средняя, двумя вести - прокрутка,
 * задержать или тапнуть дважды и вести - тащить.
 */
@SuppressLint("ClickableViewAccessibility")
open class Pad(c: Context) : View(c) {
    protected val slop = 8 * resources.displayMetrics.density
    protected var x0 = 0f; protected var y0 = 0f
    protected var lastX = 0f; protected var lastY = 0f
    protected var fingers = 0
    protected var moved = false; protected var dragging = false
    private var restX = 0f; private var restY = 0f; private var scroll = 0f
    private var tapAt = 0L; private var downAt = 0L
    protected val hold = Runnable { if (!moved && fingers == 1) onHold() }

    protected open fun onHold() { grab() }
    protected fun grab() {
        dragging = true
        Hub.button(1, true)
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
    }
    protected fun centerX(e: MotionEvent) = (0 until e.pointerCount).sumOf { e.getX(it).toDouble() }.toFloat() / e.pointerCount
    protected fun centerY(e: MotionEvent) = (0 until e.pointerCount).sumOf { e.getY(it).toDouble() }.toFloat() / e.pointerCount

    protected fun wheel(dy: Float) {
        scroll += dy / (22 * resources.displayMetrics.density)
        val n = scroll.toInt()
        if (n != 0) { scroll -= n; Hub.wheel(n) }
    }
    protected fun travel(dx: Float, dy: Float) {
        val k = 1.6f / resources.displayMetrics.density
        restX += dx * k; restY += dy * k
        val x = restX.toInt(); val y = restY.toInt()
        if (x == 0 && y == 0) return
        restX -= x; restY -= y
        Hub.move(x, y)
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        val x = centerX(e); val y = centerY(e)
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                parent.requestDisallowInterceptTouchEvent(true)
                fingers = 1; moved = false; x0 = x; y0 = y; downAt = e.eventTime
                if (e.eventTime - tapAt < 220) grab() else postDelayed(hold, 450)
            }
            MotionEvent.ACTION_POINTER_DOWN -> { fingers = maxOf(fingers, e.pointerCount); x0 = x; y0 = y; removeCallbacks(hold) }
            MotionEvent.ACTION_MOVE -> {
                if (!moved && hypot(x - x0, y - y0) > slop) { moved = true; removeCallbacks(hold) }
                if (moved) if (fingers == 1) travel(x - lastX, y - lastY) else if (e.pointerCount > 1) wheel(y - lastY)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                removeCallbacks(hold)
                val tap = !moved && e.actionMasked == MotionEvent.ACTION_UP && e.eventTime - downAt < 400
                if (dragging) { Hub.button(1, false); dragging = false; if (tap) Hub.click(1) }        // двойной тап без движения - двойной щелчок
                else if (tap) { Hub.click(when (fingers) { 1 -> 1; 2 -> 2; else -> 3 }); if (fingers == 1) tapAt = e.eventTime }
                fingers = 0
            }
        }
        lastX = x; lastY = y
        if (e.actionMasked == MotionEvent.ACTION_POINTER_UP) {                                         // центр прыгнет: берём оставшихся
            val left = (0 until e.pointerCount).filter { it != e.actionIndex }
            lastX = left.map { e.getX(it) }.average().toFloat(); lastY = left.map { e.getY(it) }.average().toFloat()
        }
        return true
    }
}

/** Картинка экрана компьютера с касаниями. touch: палец сразу щёлкает по месту, иначе работает как тачпад. */
@SuppressLint("ViewConstructor", "ClickableViewAccessibility")
class ScreenView(c: Context, private val state: (String) -> Unit) : FrameLayout(c) {
    var touch = true
    private var vw = 1920; private var vh = 1080
    private var zoom = 1f; private var panX = 0f; private var panY = 0f
    private var curX = 0; private var curY = 0
    private var viewer: Viewer? = null
    private val texture = TextureView(c)
    private val over = Over(c)
    private val m = Matrix()

    init {
        setBackgroundColor(0xFF000000.toInt())
        addView(texture, LayoutParams(-1, -1))
        addView(over, LayoutParams(-1, -1))
        texture.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
            override fun onSurfaceTextureAvailable(s: SurfaceTexture, w: Int, h: Int) {
                viewer?.close()
                viewer = Viewer(Surface(s), { a, b -> post { vw = a; vh = b; place() } }, { x, y -> if (x != curX || y != curY) { curX = x; curY = y; postInvalidateOver() } }, { t -> post { state(t) } })
                place()
            }
            override fun onSurfaceTextureSizeChanged(s: SurfaceTexture, w: Int, h: Int) = place()
            override fun onSurfaceTextureDestroyed(s: SurfaceTexture): Boolean { viewer?.close(); viewer = null; return true }
            override fun onSurfaceTextureUpdated(s: SurfaceTexture) {}
        }
    }
    private fun postInvalidateOver() = over.postInvalidate()
    private fun fit() = minOf(width / vw.toFloat(), height / vh.toFloat()) * zoom
    private fun place() {
        if (width == 0 || height == 0) return
        val k = fit()
        val w = vw * k; val h = vh * k
        panX = if (w <= width) (width - w) / 2 else panX.coerceIn(width - w, 0f)
        panY = if (h <= height) (height - h) / 2 else panY.coerceIn(height - h, 0f)
        m.setScale(w / width, h / height)
        m.postTranslate(panX, panY)
        texture.setTransform(m)
        over.invalidate()
    }
    override fun onLayout(ch: Boolean, l: Int, t: Int, r: Int, b: Int) { super.onLayout(ch, l, t, r, b); if (ch) place() }

    private inner class Over(c: Context) : Pad(c) {
        private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFFFBF7EE.toInt() }
        private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFF161B26.toInt(); style = Paint.Style.STROKE; strokeWidth = 1.5f * resources.displayMetrics.density }
        private val arrow = Path()
        private var spread = 0f; private var pinching = false; private var zoomed = false

        override fun onDraw(g: Canvas) {
            // Картинка с компьютера может быть уменьшена, указатель приходит в точках его экрана.
            val x = panX + curX.toFloat() / Hub.pcW * vw * fit(); val y = panY + curY.toFloat() / Hub.pcH * vh * fit()
            val u = resources.displayMetrics.density * 1.1f
            arrow.rewind()
            arrow.moveTo(x, y); arrow.lineTo(x, y + 14 * u); arrow.lineTo(x + 3.6f * u, y + 10.6f * u); arrow.lineTo(x + 10 * u, y + 10.4f * u); arrow.close()
            g.drawPath(arrow, fill); g.drawPath(arrow, line)
        }
        private fun aim(x: Float, y: Float) = Hub.point((x - panX) / (vw * fit()), (y - panY) / (vh * fit()))
        override fun onHold() { if (touch) { aim(lastX, lastY); Hub.click(2); moved = true; performHapticFeedback(HapticFeedbackConstants.LONG_PRESS); fingers = 9 } else super.onHold() }

        override fun onTouchEvent(e: MotionEvent): Boolean {
            if (e.actionMasked == MotionEvent.ACTION_DOWN) { pinching = false; zoomed = false }
            if (e.pointerCount == 2) {
                val d = hypot(e.getX(0) - e.getX(1), e.getY(0) - e.getY(1))
                val cx = centerX(e); val cy = centerY(e)
                if (e.actionMasked == MotionEvent.ACTION_POINTER_DOWN) { spread = d; pinching = true; super.onTouchEvent(e); return true }
                if (pinching && e.actionMasked == MotionEvent.ACTION_MOVE) {
                    if (!zoomed && abs(d - spread) > slop * 3) { zoomed = true; spread = d; moved = true; lastX = cx; lastY = cy }
                    if (zoomed) {
                        val old = zoom
                        zoom = (zoom * d / spread.coerceAtLeast(1f)).coerceIn(1f, 6f)
                        panX = cx - (lastX - panX) * zoom / old
                        panY = cy - (lastY - panY) * zoom / old
                        spread = d; lastX = cx; lastY = cy
                        place()
                        return true
                    }
                }
            }
            if (!touch) { super.onTouchEvent(e); return true }
            val x = centerX(e); val y = centerY(e)
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> { fingers = 1; moved = false; x0 = x; y0 = y; postDelayed(hold, 500) }
                MotionEvent.ACTION_POINTER_DOWN -> { fingers = maxOf(fingers, e.pointerCount); x0 = x; y0 = y; removeCallbacks(hold); if (dragging) { Hub.button(1, false); dragging = false } }
                MotionEvent.ACTION_MOVE -> {
                    if (!moved && hypot(x - x0, y - y0) > slop) {
                        moved = true
                        removeCallbacks(hold)
                        if (fingers == 1) { aim(x0, y0); Hub.button(1, true); dragging = true }
                    }
                    if (dragging) aim(x, y) else if (moved && fingers == 2 && e.pointerCount == 2) wheel(y - lastY)
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    removeCallbacks(hold)
                    if (dragging) { Hub.button(1, false); dragging = false }
                    else if (!moved && e.actionMasked == MotionEvent.ACTION_UP) { aim(x0, y0); Hub.click(if (fingers >= 2) 2 else 1) }
                    fingers = 0
                }
            }
            lastX = x; lastY = y
            return true
        }
    }
}
