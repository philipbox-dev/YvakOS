// Камера и микрофон компьютера: смотреть, слушать, снимать на телефон. Кадры приходят готовыми JPEG.
package inc.yvak.connect

import android.annotation.SuppressLint
import android.content.ContentValues
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.MediaMuxer
import android.net.Uri
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.provider.MediaStore
import android.view.Surface
import android.view.View
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.io.IOException
import java.nio.ByteBuffer
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.concurrent.thread

private const val RATE = 48000
private const val FOLDER = "ЫвакОС"

class CamItem(val index: Int, val name: String)

@SuppressLint("StaticFieldLeak")
object Watch {
    var cams by mutableStateOf<List<CamItem>?>(null); private set
    var micName by mutableStateOf<String?>(null); private set
    var camera by mutableStateOf<Int?>(null); private set
    var listening by mutableStateOf(false); private set
    var recording by mutableStateOf(false); private set
    var recordStart by mutableStateOf(0L); private set
    var frame by mutableStateOf<Bitmap?>(null); private set

    private val ui = Handler(Looper.getMainLooper())
    @Volatile private var camLink: Link? = null
    @Volatile private var micLink: Link? = null
    @Volatile private var session = 0
    @Volatile private var micSession = 0
    @Volatile private var recorder: Recorder? = null
    @Volatile private var lastJpeg: ByteArray? = null

    fun refresh() {
        thread(name = "cam-list", isDaemon = true) {
            val text = runCatching {
                val l = Hub.second()
                try { l.send(M.CAMS); l.wait(M.CAMS).text() } finally { l.close() }
            }.getOrNull()
            val lines = text.orEmpty().lines().filter { it.length > 2 }
            ui.post {
                micName = lines.firstOrNull { it.startsWith("m ") }?.substring(2)
                cams = lines.mapNotNull { s -> s.substringBefore(' ').toIntOrNull()?.let { CamItem(it, s.substringAfter(' ')) } }
            }
        }
    }

    fun show(index: Int) {
        hide()
        val my = ++session
        camera = index
        thread(name = "pc-camera", isDaemon = true, priority = Thread.MAX_PRIORITY) {
            val end = runCatching {
                val l = Hub.second()
                camLink = l
                if (my != session) { l.close(); return@runCatching }
                l.keepAlive()
                l.send(M.CAM_ON, byteArrayOf(index.toByte()))
                val pool = arrayOfNulls<Bitmap>(3)       // один на экране, один ждёт показа, один под новый кадр
                var n = 0
                while (my == session) {
                    val m = l.recv()
                    if (m.what == M.CAM_OFF) throw IOException("Камера занята, отключена или не ответила")
                    if (m.what != M.CAM) continue
                    val o = BitmapFactory.Options().apply { inMutable = true; inBitmap = pool[n % 3] }
                    val b = runCatching { BitmapFactory.decodeByteArray(m.raw, 1, m.size, o) }
                        .getOrElse { BitmapFactory.decodeByteArray(m.raw, 1, m.size, BitmapFactory.Options().apply { inMutable = true }) } ?: continue
                    pool[n++ % 3] = b
                    lastJpeg = m.raw
                    recorder?.picture(b)
                    ui.post { if (my == session) { frame = b; tick++ } }
                }
            }
            camLink?.close()
            ui.post { if (my == session) { hide(); end.exceptionOrNull()?.let { Hub.say(it.message ?: "Камера отключилась") } } }
        }
    }
    /** Растёт с каждым кадром: картинка в памяти та же, а перерисовать надо. */
    var tick by mutableStateOf(0); private set

    fun hide() {
        session++
        camera = null
        frame = null
        lastJpeg = null
        camLink?.close()
        camLink = null
        if (recording && recorder?.video == true) stopRecord()
    }

    fun listen(on: Boolean) {
        if (on == listening) return
        listening = on
        syncMic()
    }
    /** Микрофон нужен, пока его слушают или пишут. */
    private fun syncMic() {
        val need = listening || recorder?.audio == true
        if (!need) { micSession++; micLink?.close(); micLink = null; return }
        if (micLink != null) return
        val my = ++micSession
        thread(name = "pc-mic", isDaemon = true, priority = Thread.MAX_PRIORITY) {
            val track = player()
            val end = runCatching {
                val l = Hub.second()
                micLink = l
                if (my != micSession) { l.close(); return@runCatching }
                l.keepAlive()
                l.send(M.MIC_ON)
                track.play()
                while (my == micSession) {
                    val m = l.recv()
                    if (m.what == M.MIC_OFF) throw IOException("Микрофон компьютера не включился")
                    if (m.what != M.MIC) continue
                    val pcm = m.body()
                    if (listening) track.write(pcm, 0, pcm.size, AudioTrack.WRITE_NON_BLOCKING)
                    recorder?.sound(pcm)
                }
            }
            track.release()
            ui.post {
                if (my != micSession) return@post
                micLink?.close(); micLink = null; listening = false
                if (recording && recorder?.video == false) stopRecord()
                end.exceptionOrNull()?.let { Hub.say(it.message ?: "Микрофон отключился") }
            }
        }
    }
    private fun player(): AudioTrack {
        val min = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        return AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
            .setAudioFormat(AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setBufferSizeInBytes(maxOf(min * 2, RATE * 2 / 5)).build()
    }

    /** Камера открыта - пишем видео со звуком, если микрофон есть. Закрыта - пишем один звук. */
    fun startRecord(c: Context) {
        if (recording) return
        val withVideo = camera != null
        val withSound = micName != null
        if (!withVideo && !withSound) return
        recorder = runCatching { Recorder(c.applicationContext, withVideo, withSound) }.getOrElse { Hub.say("Запись не началась: ${it.message}"); return }
        recording = true
        recordStart = System.currentTimeMillis()
        syncMic()
    }
    fun stopRecord() {
        val r = recorder ?: return
        recorder = null
        recording = false
        syncMic()
        thread(name = "rec-end") {
            val where = if (r.video) "Фильмы" else "Музыка"
            Hub.say(if (r.finish()) "Запись сохранена: $where, папка $FOLDER" else "Записывать было нечего")
        }
    }

    fun photo(c: Context) {
        val jpeg = lastJpeg ?: return
        thread(name = "photo") {
            val ok = runCatching {
                val uri = place(c, MediaStore.Images.Media.EXTERNAL_CONTENT_URI, Environment.DIRECTORY_PICTURES, "jpg", "image/jpeg")
                c.contentResolver.openOutputStream(uri).use { o -> checkNotNull(o).write(jpeg, 1, jpeg.size - 1) }
                ready(c, uri)
            }.isSuccess
            Hub.say(if (ok) "Снимок сохранён: Картинки, папка $FOLDER" else "Снимок не сохранился")
        }
    }
    fun close() { stopRecord(); hide(); listen(false); cams = null }
}

internal fun place(c: Context, table: Uri, dir: String, ext: String, mime: String): Uri {
    val name = (if (ext == "m4a") "Микрофон " else "Камера ") + SimpleDateFormat("yyyy-MM-dd HH-mm-ss", Locale.ROOT).format(Date()) + "." + ext
    val v = ContentValues().apply {
        put(MediaStore.MediaColumns.DISPLAY_NAME, name)
        put(MediaStore.MediaColumns.MIME_TYPE, mime)
        put(MediaStore.MediaColumns.RELATIVE_PATH, "$dir/$FOLDER")
        put(MediaStore.MediaColumns.IS_PENDING, 1)
    }
    return c.contentResolver.insert(table, v) ?: throw IOException("нет места на телефоне")
}
internal fun ready(c: Context, uri: Uri) { c.contentResolver.update(uri, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null) }

/** Запись в MP4. Время обеих дорожек от одних часов, поэтому звук не разъезжается с картинкой. */
class Recorder(private val c: Context, val video: Boolean, val audio: Boolean) {
    private class Piece(val sound: Boolean, val data: ByteArray, val time: Long, val flags: Int)
    private val uri = if (video) place(c, MediaStore.Video.Media.EXTERNAL_CONTENT_URI, Environment.DIRECTORY_MOVIES, "mp4", "video/mp4")
        else place(c, MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, Environment.DIRECTORY_MUSIC, "m4a", "audio/mp4")
    private val file: ParcelFileDescriptor = c.contentResolver.openFileDescriptor(uri, "rw") ?: throw IOException("файл не открылся")
    private val muxer = MediaMuxer(file.fileDescriptor, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
    private val base = System.nanoTime() / 1000
    private val waiting = ArrayList<Piece>()
    private var videoTrack = -1
    private var audioTrack = -1
    private var started = false
    private var written = false
    private var over = false

    private var videoCodec: MediaCodec? = null
    private var surface: Surface? = null
    private var width = 0
    private var height = 0
    private val soundCodec: MediaCodec? = if (!audio) null else MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC).apply {
        configure(MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, RATE, 1).apply {
            setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            setInteger(MediaFormat.KEY_BIT_RATE, 128_000)
        }, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        start()
    }
    private var soundTime = -1L
    private val videoLock = Any()
    private val soundLock = Any()

    fun picture(b: Bitmap) = synchronized(videoLock) {
        if (over || !video) return
        val codec = videoCodec ?: openVideo(b.width and 1.inv(), b.height and 1.inv()) ?: return
        val s = surface ?: return
        runCatching {
            val canvas = s.lockHardwareCanvas()
            try { canvas.drawBitmap(b, null, Rect(0, 0, width, height), null) } finally { s.unlockCanvasAndPost(canvas) }
            drain(codec, false, 0)
        }
        Unit
    }
    private fun openVideo(w: Int, h: Int): MediaCodec? = runCatching {
        width = w; height = h
        MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC).apply {
            configure(MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
                setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
                setInteger(MediaFormat.KEY_BIT_RATE, w * h * 6)
                setInteger(MediaFormat.KEY_FRAME_RATE, 30)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 2)
            }, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            surface = createInputSurface()
            start()
            videoCodec = this
        }
    }.onFailure { Hub.say("Телефон не смог закодировать видео: ${it.message}"); over = true }.getOrNull()

    fun sound(pcm: ByteArray) = synchronized(soundLock) {
        val codec = soundCodec
        if (over || codec == null) return
        val length = pcm.size / 2 * 1_000_000L / RATE
        val real = System.nanoTime() / 1000 - base - length
        if (soundTime < 0 || real - soundTime > 200_000) soundTime = maxOf(real, 0)          // начало или пропуск в сети
        runCatching {
            val i = codec.dequeueInputBuffer(20_000)
            if (i >= 0) {
                val room = codec.getInputBuffer(i)
                if (room != null) { room.clear(); room.put(pcm, 0, minOf(pcm.size, room.capacity())) }
                codec.queueInputBuffer(i, 0, if (room == null) 0 else minOf(pcm.size, room.capacity()), soundTime, 0)
            }
            soundTime += length
            drain(codec, true, 0)
        }
        Unit
    }

    private fun drain(codec: MediaCodec, sound: Boolean, wait: Long) {
        val info = MediaCodec.BufferInfo()
        while (true) {
            val o = codec.dequeueOutputBuffer(info, wait)
            if (o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) { synchronized(muxer) { if (!started) { val t = muxer.addTrack(codec.outputFormat); if (sound) audioTrack = t else videoTrack = t; begin(false) } }; continue }
            if (o < 0) return
            val out = codec.getOutputBuffer(o)
            if (out != null && info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0) {
                val data = ByteArray(info.size).also { out.position(info.offset); out.get(it) }
                val time = if (sound) info.presentationTimeUs else info.presentationTimeUs - base
                synchronized(muxer) { waiting += Piece(sound, data, maxOf(time, 0), info.flags); begin(waiting.size > 300); flush() }
            }
            codec.releaseOutputBuffer(o, false)
            if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) return
        }
    }
    /** Дорожки добавляются только до начала, поэтому первые куски ждут обе. force - вторая так и не пришла. */
    private fun begin(force: Boolean) {
        val all = (!video || videoTrack >= 0) && (!audio || audioTrack >= 0)
        if (started || !(all || force) || (videoTrack < 0 && audioTrack < 0)) return
        muxer.start()
        started = true
    }
    private fun flush() {
        if (!started) return
        for (p in waiting) {
            val t = if (p.sound) audioTrack else videoTrack
            if (t < 0) continue
            val info = MediaCodec.BufferInfo().apply { set(0, p.data.size, p.time, p.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM.inv()) }
            runCatching { muxer.writeSampleData(t, ByteBuffer.wrap(p.data), info); written = true }
        }
        waiting.clear()
    }

    /** true - файл готов. Пустой файл убирается. */
    fun finish(): Boolean {
        synchronized(videoLock) {
            over = true
            videoCodec?.let { v -> runCatching { v.signalEndOfInputStream(); drain(v, false, 200_000) }; runCatching { v.stop() }; v.release() }
            surface?.release()
        }
        synchronized(soundLock) {
            soundCodec?.let { a ->
                runCatching { val i = a.dequeueInputBuffer(100_000); if (i >= 0) a.queueInputBuffer(i, 0, 0, maxOf(soundTime, 0), MediaCodec.BUFFER_FLAG_END_OF_STREAM); drain(a, true, 100_000) }
                runCatching { a.stop() }
                a.release()
            }
        }
        val ok = synchronized(muxer) {
            runCatching { begin(true); flush() }
            val closed = !started || runCatching { muxer.stop() }.isSuccess
            muxer.release()
            closed && written
        }
        file.close()
        runCatching { if (ok) ready(c, uri) else c.contentResolver.delete(uri, null, null) }
        return ok
    }
}

/** Картинка камеры, вписанная в окно. */
class CameraView(c: Context) : View(c) {
    var picture: Bitmap? = null
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val to = Rect()
    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(Color.BLACK)
        val b = picture ?: return
        val k = minOf(width.toFloat() / b.width, height.toFloat() / b.height)
        val w = (b.width * k).toInt(); val h = (b.height * k).toInt()
        to.set((width - w) / 2, (height - h) / 2, (width + w) / 2, (height + h) / 2)
        canvas.drawBitmap(b, null, to, paint)
    }
}
