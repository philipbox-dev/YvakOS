// Картинка и звук: экран телефона на компьютер, звук в обе стороны, экран компьютера на телефон.
package inc.yvak.connect

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioPlaybackCaptureConfiguration
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.os.SystemClock
import android.view.Surface
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import kotlin.concurrent.thread

private const val RATE = 48000

/** Экран и звук телефона, показанные компьютеру. */
@SuppressLint("StaticFieldLeak")
object Cast {
    var screen by mutableStateOf(false); private set
    var sound by mutableStateOf(false); private set
    val running get() = screen || sound
    private var projection: MediaProjection? = null
    private var display: VirtualDisplay? = null
    private var encoder: MediaCodec? = null
    private var watch: DisplayManager.DisplayListener? = null
    private var audio: AudioManager? = null
    private var oldVolume = -1
    private var codecThread: HandlerThread? = null
    private var ctx: Context? = null
    @Volatile private var session = 0
    @Volatile private var video: Link? = null
    private var limit = 1600                       // длинная сторона картинки

    fun start(c: Context, data: Intent, wantScreen: Boolean, wantSound: Boolean) {
        stop()
        ctx = c
        val p = c.getSystemService(MediaProjectionManager::class.java).getMediaProjection(android.app.Activity.RESULT_OK, data) ?: return
        projection = p
        p.registerCallback(object : MediaProjection.Callback() { override fun onStop() { LinkService.castStop(c); stop() } }, Handler(Looper.getMainLooper()))
        val my = ++session
        screen = wantScreen
        sound = wantSound
        if (wantSound) startSound(c, p, my)
        if (wantScreen) startScreen(c, p, my)
    }
    /** Связь пропала: показ ждёт её возвращения, но не вечно. */
    fun linkLost() {
        val my = session
        Handler(Looper.getMainLooper()).postDelayed({ if (running && my == session && Hub.phase != Phase.ONLINE) ctx?.let { LinkService.castStop(it) } }, 30_000)
    }

    fun stop() {
        ++session
        screen = false; sound = false
        watch?.let { ctx?.getSystemService(DisplayManager::class.java)?.unregisterDisplayListener(it) }
        watch = null
        display?.release(); display = null
        encoder?.let { runCatching { it.stop() }; it.release() }; encoder = null
        codecThread?.quitSafely(); codecThread = null
        if (oldVolume >= 0) runCatching { audio?.setStreamVolume(AudioManager.STREAM_MUSIC, oldVolume, 0) }
        oldVolume = -1
        projection?.let { projection = null; it.stop() }
    }

    private fun size(c: Context): Triple<Int, Int, Int> {
        val m = android.util.DisplayMetrics()
        @Suppress("DEPRECATION") c.getSystemService(DisplayManager::class.java).getDisplay(android.view.Display.DEFAULT_DISPLAY).getRealMetrics(m)
        val k = minOf(1f, limit.toFloat() / maxOf(m.widthPixels, m.heightPixels))
        return Triple((m.widthPixels * k).toInt() and 15.inv(), (m.heightPixels * k).toInt() and 15.inv(), m.densityDpi)
    }

    private fun startScreen(c: Context, p: MediaProjection, my: Int) {
        thread(name = "cast-video", isDaemon = true) {
            var first = true
            var refused = false
            // Связь оборвалась - подключаемся заново: второй раз разрешение на показ Android бы не дал.
            while (my == session && !refused) {
                val link = Hub.secondWhile { my == session } ?: break
                runCatching {
                    link.send(M.PSCREEN_ON)
                    video = link
                    Handler(Looper.getMainLooper()).post {
                        if (my != session) link.close()
                        else if (first) { first = false; encode(c, p, my) }
                        else runCatching { encoder?.setParameters(Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) }) }
                    }
                    while (my == session) {
                        val m = link.recv()
                        if (m.what == M.PSCREEN_OFF || m.what == M.RESULT) { if (m.what == M.RESULT) Hub.say(m.text()); refused = true; break }
                    }
                }
                video = null
                link.close()
            }
            if (my == session) stopLater()
        }
    }
    private fun stopLater() { Handler(Looper.getMainLooper()).post { ctx?.let { LinkService.castStop(it) }; stop() } }

    private fun encode(c: Context, p: MediaProjection, my: Int) {
        val t = HandlerThread("cast-codec").apply { start() }
        codecThread = t
        // Кодировщики разборчивы: начинаем с лучшего, потом просим всё проще. exact - профиль и уровень названы явно.
        fun open(w: Int, h: Int, exact: Boolean): Pair<MediaCodec, Surface> {
            val f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
                setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
                setInteger(MediaFormat.KEY_BIT_RATE, 6_000_000)
                setInteger(MediaFormat.KEY_FRAME_RATE, 30)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 4)
                if (exact) {
                    setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline)
                    setInteger(MediaFormat.KEY_LEVEL, MediaCodecInfo.CodecProfileLevel.AVCLevel4)
                }
                setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 500_000)
            }
            val e = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            var head = ByteArray(0)
            e.setCallback(object : MediaCodec.Callback() {
                override fun onInputBufferAvailable(e: MediaCodec, i: Int) {}
                override fun onOutputFormatChanged(e: MediaCodec, f: MediaFormat) {}
                override fun onError(e: MediaCodec, x: MediaCodec.CodecException) { stopLater() }
                override fun onOutputBufferAvailable(e: MediaCodec, i: Int, info: MediaCodec.BufferInfo) {
                    val to = video
                    runCatching {
                        val b = ByteArray(info.size)
                        e.getOutputBuffer(i)!!.apply { position(info.offset); limit(info.offset + info.size) }.get(b)
                        e.releaseOutputBuffer(i, false)
                        if (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0) { head = b; return }
                        val h = if (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME != 0 && !b.starts(head)) head else ByteArray(0)
                        if (my == session) to?.send(M.PVIDEO, le32((info.presentationTimeUs / 1000).toInt()) + h + b)
                    }.onFailure { if (my == session) to?.close() }
                }
            }, Handler(t.looper))
            try {
                e.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                val s = e.createInputSurface()
                e.start()
                return e to s
            } catch (x: Exception) { e.release(); throw x }
        }
        fun best(w: Int, h: Int) = runCatching { open(w, h, true) }.getOrElse { open(w, h, false) }
        runCatching {
            var (w, h, dpi) = size(c)
            val first = runCatching { best(w, h) }.getOrElse { limit = 1280; size(c).let { n -> w = n.first; h = n.second }; best(w, h) }
            encoder = first.first
            display = p.createVirtualDisplay("YvakConnect", w, h, dpi, DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, first.second, null, null)
            // Телефон повернули: кодеру нужен другой размер.
            val l = object : DisplayManager.DisplayListener {
                override fun onDisplayAdded(id: Int) {}
                override fun onDisplayRemoved(id: Int) {}
                override fun onDisplayChanged(id: Int) {
                    val n = size(c)
                    if (my != session || (n.first == w && n.second == h)) return
                    w = n.first; h = n.second
                    runCatching {
                        val next = best(w, h)
                        display?.resize(w, h, n.third)
                        display?.surface = next.second
                        encoder?.let { runCatching { it.stop() }; it.release() }
                        encoder = next.first
                    }.onFailure { stopLater() }
                }
            }
            watch = l
            c.getSystemService(DisplayManager::class.java).registerDisplayListener(l, Handler(Looper.getMainLooper()))
        }.onFailure { Hub.say("Телефон не смог закодировать экран: ${it.message ?: it.javaClass.simpleName}"); stopLater() }
    }
    private fun ByteArray.starts(p: ByteArray) = size >= p.size && p.indices.all { this[it] == p[it] }

    @SuppressLint("MissingPermission")
    private fun startSound(c: Context, p: MediaProjection, my: Int) {
        val rec = runCatching {
            val cfg = AudioPlaybackCaptureConfiguration.Builder(p).addMatchingUsage(AudioAttributes.USAGE_MEDIA)
                .addMatchingUsage(AudioAttributes.USAGE_GAME).addMatchingUsage(AudioAttributes.USAGE_UNKNOWN).build()
            AudioRecord.Builder().setAudioPlaybackCaptureConfig(cfg).setBufferSizeInBytes(RATE * 4 / 5)
                .setAudioFormat(AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_IN_STEREO).build()).build()
        }.getOrElse { Hub.say("Звук телефона не взять: ${it.message}"); sound = false; return }
        // Музыка играет на компьютере, динамик телефона пусть молчит. Захвату громкость не мешает.
        audio = c.getSystemService(AudioManager::class.java).also { a ->
            oldVolume = a.getStreamVolume(AudioManager.STREAM_MUSIC)
            runCatching { a.setStreamVolume(AudioManager.STREAM_MUSIC, 0, 0) }
        }
        thread(name = "cast-sound", isDaemon = true, priority = Thread.MAX_PRIORITY) {
            val b = ByteArray(RATE * 4 / 50)
            var heard = runCatching { rec.startRecording() }.isSuccess
            while (heard && my == session) {
                val link = Hub.secondWhile { my == session } ?: break
                // Ответы на пинг надо забирать, иначе тишину сети не заметить.
                thread(name = "cast-sound-in", isDaemon = true) { runCatching { while (true) link.recv() }; link.close() }
                runCatching {
                    link.send(M.PSOUND_ON, le32(RATE) + byteArrayOf(2))
                    while (my == session) {
                        val n = rec.read(b, 0, b.size)
                        if (n < 0) { heard = false; break }
                        link.send(M.PSOUND, b, 0, n)
                    }
                    link.send(M.PSOUND_OFF)
                }
                link.close()
            }
            runCatching { rec.stop() }
            rec.release()
            if (my == session) stopLater()
        }
    }
}

/** Звук компьютера в телефоне. */
object Player {
    var on by mutableStateOf(false); private set
    @Volatile private var link: Link? = null

    @Volatile private var turn = 0

    fun stop() { on = false; ++turn; link?.close(); link = null }
    fun start() {
        if (on) return
        on = true
        val my = ++turn
        thread(name = "pc-sound", isDaemon = true, priority = Thread.MAX_PRIORITY) {
            val min = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT)
            val t = AudioTrack.Builder()
                .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).setAllowedCapturePolicy(AudioAttributes.ALLOW_CAPTURE_BY_NONE).build())
                .setAudioFormat(AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build())
                .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY).setBufferSizeInBytes(maxOf(min * 2, RATE * 4 / 5)).build()
            val gap = ByteArray(RATE * 4 / 1000 * 60)
            // Звук выключает только человек. Связь оборвалась - ждём её и продолжаем.
            while (on && my == turn) {
                val l = Hub.secondWhile { on && my == turn } ?: break
                link = l
                runCatching {
                    if (!on) l.close()
                    l.send(M.SOUND_ON)
                    t.play()
                    var holes = -1
                    while (on && my == turn) {
                        val m = l.recv()
                        if (m.what != M.SOUND) continue
                        // Запас доиграл: набираем 60 мс заново, иначе дальше звук идёт клочками.
                        t.underrunCount.let { if (it != holes) { holes = it; t.write(gap, 0, gap.size, AudioTrack.WRITE_NON_BLOCKING) } }
                        // Не ждём: если телефон отстал, лишнее пропадёт, а задержка не вырастет.
                        t.write(m.raw, 1, m.size, AudioTrack.WRITE_NON_BLOCKING)
                    }
                }
                l.close()
            }
            t.release()
        }
    }
}

/**
 * Экран компьютера: принимает кадры и рисует их на поверхность.
 * state говорит человеку, чего ждём: пустая строка - картинка идёт.
 */
class Viewer(private val surface: Surface, private val size: (Int, Int) -> Unit, private val cursor: (Int, Int) -> Unit, private val state: (String) -> Unit) {
    @Volatile private var alive = true
    @Volatile private var link: Link? = null
    private var simple = 0                          // 0 аппаратный декодер, 1 он же без особых просьб, 2 программный
    private var drawn = 0
    fun close() { alive = false; link?.close() }
    init {
        thread(name = "pc-screen", isDaemon = true, priority = Thread.MAX_PRIORITY) {
            state("Жду картинку с компьютера")
            while (alive) {
                runCatching { show() }.onFailure { e ->
                    if (!alive) return@onFailure
                    if (e is MediaCodec.CodecException || e is IllegalStateException || e is IllegalArgumentException) next()
                    else state("Связь прервалась, подключаюсь снова")
                }
                if (alive) Thread.sleep(500)
            }
        }
    }
    private fun next() {
        if (simple < 2) { ++simple; state("Декодер телефона не справился, пробую другой") }
        else state("Телефон не может показать это видео")
    }
    private fun decoder(): MediaCodec {
        val avc = MediaFormat.MIMETYPE_VIDEO_AVC
        if (simple == 2) MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos
            .firstOrNull { !it.isEncoder && avc in it.supportedTypes && (it.name.startsWith("c2.android.") || it.name.startsWith("OMX.google.")) }
            ?.let { return MediaCodec.createByCodecName(it.name) }
        return MediaCodec.createDecoderByType(avc)
    }
    /** Заголовки потока (SPS и PPS) из начала ключевого кадра: части декодеров они нужны до запуска. */
    private fun heads(raw: ByteArray): Pair<ByteArray, ByteArray>? {
        val at = ArrayList<Int>()
        var i = 9
        while (i + 4 < raw.size && at.size < 3) {
            if (raw[i].toInt() == 0 && raw[i + 1].toInt() == 0 && raw[i + 2].toInt() == 0 && raw[i + 3].toInt() == 1) { at.add(i); i += 4 } else ++i
        }
        if (at.size < 3 || raw[at[0] + 4].toInt() and 31 != 7 || raw[at[1] + 4].toInt() and 31 != 8) return null
        return raw.copyOfRange(at[0], at[1]) to raw.copyOfRange(at[1], at[2])
    }
    private fun open(w: Int, h: Int, key: ByteArray): MediaCodec {
        val c = decoder()
        try {
            val f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h)
            f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, MAX_BODY)
            heads(key)?.let { (a, b) -> f.setByteBuffer("csd-0", java.nio.ByteBuffer.wrap(a)); f.setByteBuffer("csd-1", java.nio.ByteBuffer.wrap(b)) }
            if (simple == 0 && android.os.Build.VERSION.SDK_INT >= 30 &&
                c.codecInfo.getCapabilitiesForType(MediaFormat.MIMETYPE_VIDEO_AVC).isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency))
                f.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
            c.configure(f, surface, null, 0)
            c.start()
            return c
        } catch (e: Throwable) { c.release(); throw e }
    }

    private fun show() {
        val l = Hub.secondWhile { alive } ?: return
        link = l
        var codec: MediaCodec? = null
        val info = MediaCodec.BufferInfo()
        var w = 0; var h = 0
        try {
            if (!alive) return
            l.send(M.SCREEN_ON)
            drawn = 0
            var first = 0L
            while (alive) {
                val m = l.recv()
                if (m.what == M.VIDEO_HEAD && m.size >= 4) {
                    w = m.raw.u16(1); h = m.raw.u16(3)
                    codec?.let { runCatching { it.stop() }; it.release() }
                    codec = null
                    drawn = 0; first = 0
                    size(w, h)
                }
                if (m.what == M.VIDEO && m.size >= 8) {
                    cursor(m.raw.u16(5), m.raw.u16(7))
                    if (m.size > 8 && w > 0) {
                        val c = codec ?: open(w, h, m.raw).also { codec = it }
                        if (first == 0L) first = SystemClock.elapsedRealtime()
                        var i: Int
                        do { i = c.dequeueInputBuffer(20_000); drain(c, info) } while (i < 0 && alive && (drawn > 0 || SystemClock.elapsedRealtime() - first < 2500))
                        if (i < 0) { if (alive) next(); return }
                        c.getInputBuffer(i)!!.apply { clear(); put(m.raw, 9, m.size - 8) }
                        c.queueInputBuffer(i, 0, m.size - 8, m.raw.i32(1).toLong() * 1000, 0)
                    }
                }
                codec?.let { drain(it, info) }
                // Кадры ушли в декодер, а на экране пусто: такой декодер бросаем.
                if (first != 0L && drawn == 0 && SystemClock.elapsedRealtime() - first > 2500) { next(); return }
            }
        } finally {
            l.close()
            codec?.let { runCatching { it.stop() }; it.release() }
        }
    }
    private fun drain(c: MediaCodec, info: MediaCodec.BufferInfo) {
        while (true) {
            val o = c.dequeueOutputBuffer(info, 4000)
            if (o == MediaCodec.INFO_TRY_AGAIN_LATER) return
            if (o >= 0) { c.releaseOutputBuffer(o, true); if (drawn++ == 0) state("") }
        }
    }
}
