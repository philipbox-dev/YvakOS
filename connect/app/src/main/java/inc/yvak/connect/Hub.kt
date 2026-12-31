// Связь с компьютером: поиск, соединение, пульт, буфер, файлы. Одна на всё приложение.
package inc.yvak.connect

import android.annotation.SuppressLint
import android.app.Application
import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.ContentValues
import android.content.Context
import android.graphics.Bitmap
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.provider.OpenableColumns
import android.provider.Settings
import android.webkit.MimeTypeMap
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.io.File
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.NetworkInterface
import java.net.SocketTimeoutException
import java.util.concurrent.Executors
import java.util.concurrent.LinkedBlockingQueue
import javax.net.SocketFactory

enum class Phase { IDLE, SEARCH, ONLINE }
class AppItem(val id: String, val name: String, val icon: Bitmap?)
class FileItem(val name: String, val dir: Boolean, val size: Long)
class Transfer(val name: String, val up: Boolean, val size: Long) { var done by mutableStateOf(0L); var state by mutableStateOf<String?>(null) }

@SuppressLint("StaticFieldLeak")
object Hub {
    private const val GIVE_UP_MS = 5 * 60_000L
    private lateinit var ctx: Context
    lateinit var store: Store
        private set
    private val ui = Handler(Looper.getMainLooper())
    private val work = Executors.newSingleThreadExecutor { Thread(it, "transfer").apply { isDaemon = true } }

    var phase by mutableStateOf(Phase.IDLE); private set
    var pcs by mutableStateOf<List<Pc>>(emptyList()); private set
    var current by mutableStateOf<Pc?>(null); private set
    var trouble by mutableStateOf<String?>(null)
    var volume by mutableStateOf(50); private set
    var locked by mutableStateOf(false); private set
    var canInput by mutableStateOf(true); private set
    var canScreen by mutableStateOf(true); private set
    var canFiles by mutableStateOf(true); private set
    var canWatch by mutableStateOf(false); private set
    var pcW by mutableStateOf(1920); private set
    var pcH by mutableStateOf(1080); private set
    val apps = mutableStateListOf<AppItem>()
    val transfers = mutableStateListOf<Transfer>()

    @Volatile private var link: Link? = null
    @Volatile private var wanted = false
    @Volatile var visible = false
    @Volatile private var loop: Thread? = null
    private val out = LinkedBlockingQueue<Pair<Int, ByteArray>>(2000)
    private var clipSeen: String? = null

    fun start(app: Context) {
        if (::ctx.isInitialized) return
        ctx = app.applicationContext
        store = Store(ctx)
        pcs = store.load()
        current = pcs.firstOrNull()
    }
    fun say(s: String?) { ui.post { trouble = s } }

    // ---- сеть ----
    private fun home(): Network? {
        val cm = ctx.getSystemService(ConnectivityManager::class.java)
        @Suppress("DEPRECATION")
        return cm.allNetworks.firstOrNull { n ->
            cm.getNetworkCapabilities(n)?.run {
                (hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) && !hasTransport(NetworkCapabilities.TRANSPORT_VPN)
            } == true
        }
    }
    // Мимо VPN и мобильной сети: компьютер рядом. Если телефон сам раздаёт сеть, Wi-Fi у него нет.
    private fun open(host: String, pair: Boolean, id: ByteArray, key: ByteArray): Link {
        val net = home()
        if (net != null) try { return Link.open(net.socketFactory, host, pair, id, key) }
        catch (e: UnknownPhone) { throw e } catch (e: WrongComputer) { throw e } catch (_: IOException) { }
        return Link.open(SocketFactory.getDefault(), host, pair, id, key)
    }

    /** Кто отвечает в сети: номер компьютера и адрес. */
    private fun search(ms: Int): Map<String, String> {
        val found = HashMap<String, String>()
        DatagramSocket().use { s ->
            home()?.let { n -> runCatching { n.bindSocket(s) } }
            s.broadcast = true
            val to = HashSet<InetAddress>()
            to += InetAddress.getByAddress(byteArrayOf(-1, -1, -1, -1))
            runCatching {
                NetworkInterface.getNetworkInterfaces().toList().filter { it.isUp && !it.isLoopback }.flatMap { it.interfaceAddresses }.mapNotNullTo(to) { it.broadcast }
            }
            val probe = "YVC?".toByteArray()
            val end = System.currentTimeMillis() + ms
            var next = 0L
            val buf = ByteArray(256)
            while (System.currentTimeMillis() < end) {
                if (System.currentTimeMillis() >= next) {
                    to.forEach { runCatching { s.send(DatagramPacket(probe, probe.size, it, PORT)) } }
                    next = System.currentTimeMillis() + 500
                }
                s.soTimeout = 200
                try {
                    val p = DatagramPacket(buf, buf.size)
                    s.receive(p)
                    if (p.length >= 22 && String(buf, 0, 4, Charsets.ISO_8859_1) == "YVC!") {
                        found[buf.copyOfRange(4, 20).hex()] = p.address.hostAddress ?: continue
                        if (pcs.any { found.containsKey(it.pc) }) return found
                    }
                } catch (_: SocketTimeoutException) { }
            }
        }
        return found
    }

    fun connect(pc: Pc? = null) {
        if (pc != null && pc.pc != current?.pc) { disconnect(); current = pc }
        if (current == null || wanted) return
        wanted = true
        trouble = null
        phase = Phase.SEARCH
        loop = Thread({ run() }, "link").apply { isDaemon = true; start() }
    }
    fun disconnect() {
        wanted = false
        Player.stop()
        loop?.interrupt()
        link?.close()
        loop = null
        phase = Phase.IDLE
        LinkService.stop(ctx)
    }

    private fun run() {
        val me = Thread.currentThread()
        var pause = 300L
        var alive = System.currentTimeMillis()
        while (wanted && loop === me) {
            val pc = current ?: break
            try {
                val l = try { open(pc.host, false, pc.id, pc.key) } catch (e: UnknownPhone) { throw e } catch (e: Exception) {
                    val at = search(2500)[pc.pc] ?: throw IOException("Компьютер не отвечает. Он включён и в той же сети?")
                    open(at, false, pc.id, pc.key)
                }
                link = l
                if (l.host != pc.host) remember(pc.copy(host = l.host))
                pause = 300L
                try { talk(l) } finally { alive = System.currentTimeMillis() }
            } catch (_: InterruptedException) { break
            } catch (e: UnknownPhone) { say("Компьютер не знает этот телефон. Привяжите его заново."); wanted = false
            } catch (e: Exception) { if (wanted && link == null) say(e.message) }
            link?.close()
            link = null
            Cast.linkLost()
            ui.post { if (loop === me) phase = if (wanted) Phase.SEARCH else Phase.IDLE }
            // Свёрнутому приложению незачем искать выключенный компьютер всю ночь: батарея.
            if (wanted && !visible && System.currentTimeMillis() - alive > GIVE_UP_MS) { ui.post { if (loop === me && !visible) disconnect() }; break }
            try { if (wanted) Thread.sleep(pause) } catch (_: InterruptedException) { break }
            pause = 1500L
        }
    }

    private fun talk(l: Link) {
        out.clear()
        l.send(M.INFO, phoneName().toByteArray())
        l.keepAlive()
        val sender = Thread({
            runCatching {
                while (true) {
                    val m = out.take()
                    l.send(m.first, m.second)
                }
            }
            l.close()
        }, "link-out").apply { isDaemon = true; start() }
        ui.post {
            phase = Phase.ONLINE
            trouble = null
            LinkService.start(ctx)
        }
        send(M.APPS)
        val fresh = ArrayList<AppItem>()
        try {
            while (true) {
                val m = l.recv()
                val b = m.raw
                when (m.what) {
                    M.INFO -> m.text().let { name -> current?.let { if (it.name != name) remember(it.copy(name = name)) } }
                    M.STATUS -> if (m.size >= 6) ui.post {
                        volume = b.u8(1)
                        val was = locked
                        locked = b.u8(2) and 1 != 0; canInput = b.u8(2) and 2 != 0; canScreen = b.u8(2) and 4 != 0; canFiles = b.u8(2) and 8 != 0; canWatch = b.u8(2) and 16 != 0
                        pcW = b.u16(3); pcH = b.u16(5)
                        if (was && !locked && apps.isEmpty()) send(M.APPS)
                    }
                    M.APPS -> if (m.size == 0) { val all = fresh.toList(); fresh.clear(); ui.post { apps.clear(); apps.addAll(all) } } else app(b)?.let { fresh += it }
                    M.CLIP -> if (store.flag("clip", true)) m.text().let { t -> ui.post { setClip(t) } }
                    M.GET -> download(m.text())
                    M.RESULT -> if (m.size > 0) say(m.text())
                }
            }
        } finally { sender.interrupt() }
    }

    private fun app(b: ByteArray): AppItem? = runCatching {
        var at = 1
        val id = String(b, at + 1, b.u8(at)); at += 1 + b.u8(at)
        val name = String(b, at + 1, b.u8(at)); at += 1 + b.u8(at)
        val side = b.u8(at++)
        val pic = if (side == 0) null else IntArray(side * side) { b.i32(at + it * 4) }.let { Bitmap.createBitmap(it, side, side, Bitmap.Config.ARGB_8888) }
        AppItem(id, name, pic)
    }.getOrNull()

    private fun phoneName(): String =
        (runCatching { Settings.Global.getString(ctx.contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull() ?: Build.MODEL).take(30)

    private fun remember(pc: Pc) = ui.post {
        pcs = listOf(pc) + pcs.filter { it.pc != pc.pc }
        current = pc
        store.save(pcs)
    }
    fun forget(pc: Pc) {
        if (current?.pc == pc.pc) disconnect()
        pcs = pcs.filter { it.pc != pc.pc }
        store.save(pcs)
        if (current?.pc == pc.pc) current = pcs.firstOrNull()
    }

    /** Ключ из QR одноразовый: после привязки компьютер выдаёт постоянный. */
    fun pair(code: PairCode, done: (String?) -> Unit) {
        disconnect()
        work.execute {
            val err = try {
                val l = open(code.host, true, ByteArray(16), code.key)
                try {
                    val b = l.wait(M.PAIRED).body()
                    if (b.size < 64) throw IOException("Компьютер ответил непонятно")
                    val pc = Pc(b.copyOfRange(48, 64).hex(), b.copyOfRange(0, 16), b.copyOfRange(16, 48), "ЫвакОС: " + String(b, 64, b.size - 64), code.host)
                    l.send(M.INFO, phoneName().toByteArray())
                    remember(pc)
                } finally { l.close() }
                null
            } catch (_: UnknownPhone) { "Код уже не действует. Покажите новый на компьютере."
            } catch (_: WrongComputer) { "Код не подошёл. Покажите новый на компьютере."
            } catch (e: Exception) { "Не получилось связаться с ${code.host}. Телефон и компьютер в одной сети?" }
            ui.post { if (err == null) connect(); done(err) }
        }
    }

    // ---- пульт ----
    fun send(what: Int, body: ByteArray = ByteArray(0)) { if (link != null) out.offer(what to body) }
    fun move(dx: Int, dy: Int) = send(M.MOVE, le16(dx) + le16(dy))
    fun button(n: Int, down: Boolean) = send(M.BUTTON, byteArrayOf(n.toByte(), if (down) 1 else 0))
    fun click(n: Int) { button(n, true); button(n, false) }
    fun wheel(n: Int) = send(M.WHEEL, byteArrayOf(n.coerceIn(-20, 20).toByte()))
    fun point(x: Float, y: Float) = send(M.POINT, le16((x * 65535).toInt().coerceIn(0, 65535)) + le16((y * 65535).toInt().coerceIn(0, 65535)))
    fun key(code: Int, down: Boolean) = send(M.KEY, le16(code) + byteArrayOf(if (down) 1 else 0))
    fun text(s: String) = send(M.TEXT, s.toByteArray())
    fun launch(id: String) = send(M.LAUNCH, id.toByteArray())
    fun turnVolume(v: Int) { volume = v; send(M.VOLUME, byteArrayOf(v.toByte())) }
    fun power(what: Int) = send(M.POWER, byteArrayOf(what.toByte()))

    // ---- буфер обмена ----
    private fun setClip(t: String) {
        clipSeen = t
        ctx.getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText("ЫвакОС", t))
    }
    /** Android даёт читать буфер только программе на переднем плане, поэтому зовём при возврате в окно. */
    fun offerClip() {
        if (link == null || !store.flag("clip", true)) return
        val c = ctx.getSystemService(ClipboardManager::class.java)
        val d = c.primaryClipDescription ?: return
        if (Build.VERSION.SDK_INT >= 33 && d.extras?.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE) == true) return
        if (!d.hasMimeType("text/*")) return
        val t = c.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.text?.toString() ?: return
        if (t != clipSeen) sendClip(t)
    }
    /** Текст в буфер компьютера. Из меню "Поделиться" - по прямой просьбе, поэтому переключатель не спрашиваем. */
    fun sendClip(t: String) {
        if (t.isEmpty() || t.length > 60_000) return
        clipSeen = t
        send(M.CLIP, t.toByteArray())
    }
    fun note(title: String, text: String) {
        fun cut(s: String, n: Int) = s.replace('\n', ' ').take(n)
        send(M.NOTE, (cut(title, 80) + "\n" + cut(text, 300)).toByteArray())
    }

    // ---- отдельные соединения ----
    fun second(): Link {
        val l = link ?: throw IOException("Нет связи с компьютером")
        val pc = current ?: throw IOException("Нет связи с компьютером")
        return open(l.host, false, pc.id, pc.key)
    }

    /** То же для звука и показа экрана: пока основная связь восстанавливается, ждём. null - уже не нужно. */
    fun secondWhile(need: () -> Boolean): Link? {
        while (need()) {
            if (link != null) try { return second().also { it.keepAlive() } } catch (_: IOException) { }
            Thread.sleep(300)
        }
        return null
    }

    fun list(path: String, done: (String, List<FileItem>) -> Unit) = Thread {
        val r = runCatching {
            val l = second()
            try {
                l.send(M.LIST, path.toByteArray())
                while (true) {
                    val m = l.recv()
                    if (m.what == M.RESULT) throw IOException(m.text())
                    if (m.what == M.LIST) return@runCatching m.text()
                }
                @Suppress("UNREACHABLE_CODE") ""
            } finally { l.close() }
        }
        val lines = r.getOrNull()?.split('\n')
        if (lines == null || lines[0].isEmpty()) { say(r.exceptionOrNull()?.message ?: "Папка не открылась"); return@Thread }
        val items = lines.drop(1).filter { it.length > 4 }.mapNotNull { s ->
            val sp = s.indexOf(' ', 2)
            if (sp < 0) null else FileItem(s.substring(sp + 1), s[0] == 'd', s.substring(2, sp).toLongOrNull() ?: 0)
        }.sortedWith(compareBy({ !it.dir }, { it.name.lowercase() }))
        ui.post { done(lines[0], items) }
    }.start()

    private fun track(name: String, up: Boolean, size: Long): Transfer {
        val t = Transfer(name, up, size)
        ui.post { transfers.add(0, t); if (transfers.size > 30) transfers.removeAt(30) }
        return t
    }

    fun upload(uris: List<Uri>) = uris.forEach { uri ->
        // Чужая программа могла подсунуть путь к нашим же файлам: берём только то, что ей отдал поставщик.
        if (uri.scheme != "content" || uri.authority?.startsWith(ctx.packageName) == true) return@forEach
        work.execute {
            var name = "Файл"
            var size = -1L
            runCatching {
                ctx.contentResolver.query(uri, null, null, null, null)?.use { c ->
                    if (c.moveToFirst()) {
                        c.getColumnIndex(OpenableColumns.DISPLAY_NAME).let { if (it >= 0) name = c.getString(it) ?: name }
                        c.getColumnIndex(OpenableColumns.SIZE).let { if (it >= 0 && !c.isNull(it)) size = c.getLong(it) }
                    }
                }
            }
            var copy: File? = null
            var t: Transfer? = null
            try {
                if (size < 0) copy = File.createTempFile("send", null, ctx.cacheDir).also { f ->        // размер неизвестен, а он нужен заранее
                    ctx.contentResolver.openInputStream(uri)!!.use { i -> f.outputStream().use { i.copyTo(it) } }
                    size = f.length()
                }
                t = track(name, true, size)
                (copy?.inputStream() ?: ctx.contentResolver.openInputStream(uri) ?: throw IOException("Файл не открылся")).use { input ->
                    val l = second()
                    try {
                        l.send(M.FILE, le64(size) + name.toByteArray())
                        val buf = ByteArray(256 * 1024)
                        while (true) {
                            val n = input.read(buf)
                            if (n < 0) break
                            l.send(M.DATA, buf, 0, n)
                            t.done += n
                        }
                        l.send(M.END)
                        val r = l.wait(M.RESULT).text()
                        if (r.isNotEmpty()) throw IOException(r)
                        ui.post { t.state = "Готово" }
                    } finally { l.close() }
                }
            } catch (e: Exception) { (t ?: track(name, true, 0)).let { x -> ui.post { x.state = if (e is SecurityException) "Нет доступа к файлу" else e.message ?: "Не вышло" } } } finally { copy?.delete() }
        }
    }

    fun download(path: String) = work.execute {
        val r = ctx.contentResolver
        var t: Transfer? = null
        var uri: Uri? = null
        try {
            val l = second()
            try {
                l.send(M.GET, path.toByteArray())
                while (true) {
                    val m = l.recv()
                    if (m.what == M.RESULT) throw IOException(m.text())
                    if (m.what != M.FILE || m.size < 9) continue
                    val name = String(m.raw, 9, m.raw.size - 9).substringAfterLast('/')
                    val size = m.raw.i64(1)
                    t = track(name, false, size)
                    val mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substringAfterLast('.', "").lowercase()) ?: "application/octet-stream"
                    val v = ContentValues().apply {
                        put(MediaStore.Downloads.DISPLAY_NAME, name)
                        put(MediaStore.Downloads.MIME_TYPE, mime)
                        put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/ЫвакОС")
                        put(MediaStore.Downloads.IS_PENDING, 1)
                    }
                    uri = r.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v) ?: throw IOException("Нет места на телефоне")
                    r.openOutputStream(uri)!!.use { o ->
                        while (true) {
                            val d = l.recv()
                            if (d.what == M.DATA) { o.write(d.raw, 1, d.size); t.done += d.size }
                            if (d.what == M.END) { if (d.size > 0 || t.done != size) throw IOException("Файл пришёл не целиком"); break }
                        }
                    }
                    r.update(uri, ContentValues().apply { put(MediaStore.Downloads.IS_PENDING, 0) }, null, null)
                    ui.post { t.state = "В Загрузках, папка ЫвакОС" }
                    LinkService.fileCame(ctx, name, uri, mime)
                    return@execute
                }
            } finally { l.close() }
        } catch (e: Exception) {
            uri?.let { runCatching { r.delete(it, null, null) } }
            t?.let { x -> ui.post { x.state = e.message ?: "Не вышло" } } ?: say(e.message)
        }
    }
}

/** Содержимое QR. Адрес только из домашней сети: ссылка могла прийти и с чужой страницы. */
class PairCode(val host: String, val key: ByteArray) {
    companion object {
        fun parse(s: String?): PairCode? {
            val u = runCatching { Uri.parse(s?.trim() ?: return null) }.getOrNull() ?: return null
            if (u.scheme != "yvak" || u.host != "connect") return null
            val h = u.getQueryParameter("h") ?: return null
            val k = u.getQueryParameter("k")?.lowercase()?.let { unhex(it) } ?: return null
            return if (k.size == 32 && homeAddress(h)) PairCode(h, k) else null
        }
    }
}
fun homeAddress(h: String): Boolean {
    val p = h.split('.').map { it.toIntOrNull() ?: return false }
    if (p.size != 4 || p.any { it !in 0..255 }) return false
    return p[0] == 10 || (p[0] == 192 && p[1] == 168) || (p[0] == 172 && p[1] in 16..31) || (p[0] == 169 && p[1] == 254)
}
