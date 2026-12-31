// Ывак Connect: рукопожатие и шифрованные записи. Описание в docs/connect.md, вторая сторона в
// kernel/src/net/link_proto.hpp.
package inc.yvak.connect

import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.math.BigInteger
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.AlgorithmParameters
import java.security.KeyFactory
import java.security.KeyPairGenerator
import java.security.MessageDigest
import java.security.PrivateKey
import java.security.SecureRandom
import java.security.interfaces.ECPublicKey
import java.security.spec.ECGenParameterSpec
import java.security.spec.ECParameterSpec
import java.security.spec.ECPoint
import java.security.spec.ECPublicKeySpec
import javax.crypto.Cipher
import javax.crypto.KeyAgreement
import javax.crypto.Mac
import javax.crypto.spec.IvParameterSpec
import javax.crypto.spec.SecretKeySpec

const val PORT = 8470
const val MAX_BODY = 1 shl 20
private const val PING_MS = 4_000L
private const val SILENT_MS = 15_000

object M {
    const val INFO = 1; const val PING = 2; const val PAIRED = 3; const val STATUS = 4
    const val MOVE = 10; const val BUTTON = 11; const val WHEEL = 12; const val POINT = 13; const val KEY = 14; const val TEXT = 15
    const val SCREEN_ON = 20; const val SCREEN_OFF = 21; const val VIDEO_HEAD = 22; const val VIDEO = 23
    const val SOUND_ON = 24; const val SOUND_OFF = 25; const val SOUND = 26
    const val PSOUND_ON = 30; const val PSOUND_OFF = 31; const val PSOUND = 32
    const val PSCREEN_ON = 33; const val PSCREEN_OFF = 34; const val PVIDEO = 35
    const val APPS = 40; const val LAUNCH = 41; const val CLIP = 42; const val VOLUME = 43; const val POWER = 44; const val NOTE = 45
    const val FILE = 50; const val DATA = 51; const val END = 52; const val RESULT = 53; const val LIST = 54; const val GET = 55
    const val CAMS = 60; const val CAM_ON = 61; const val CAM_OFF = 62; const val CAM = 63; const val MIC_ON = 64; const val MIC_OFF = 65; const val MIC = 66
}

class UnknownPhone : IOException("Компьютер не знает этот телефон")
class WrongComputer : IOException("Это другой компьютер")

object Proto {
    const val HELLO = 102
    const val ANSWER = 118
    val curve: ECParameterSpec by lazy {
        AlgorithmParameters.getInstance("EC").apply { init(ECGenParameterSpec("secp256r1")) }.getParameterSpec(ECParameterSpec::class.java)
    }

    fun hmac(key: ByteArray, vararg parts: ByteArray): ByteArray =
        Mac.getInstance("HmacSHA256").run { init(SecretKeySpec(key, "HmacSHA256")); parts.forEach { update(it) }; doFinal() }

    private fun fixed(v: BigInteger) = ByteArray(32).also { out ->
        val b = v.toByteArray()
        val n = minOf(32, b.size)
        b.copyInto(out, 32 - n, b.size - n)
    }
    fun point(k: ECPublicKey) = byteArrayOf(4) + fixed(k.w.affineX) + fixed(k.w.affineY)

    /** Точка от другой стороны: проверяем, что она на кривой, не полагаясь на поставщика шифров. */
    fun shared(mine: PrivateKey, peer: ByteArray): ByteArray {
        if (peer.size != 65 || peer[0] != 4.toByte()) throw WrongComputer()
        val x = BigInteger(1, peer.copyOfRange(1, 33))
        val y = BigInteger(1, peer.copyOfRange(33, 65))
        val p = (curve.curve.field as java.security.spec.ECFieldFp).p
        val right = (x * x * x + curve.curve.a * x + curve.curve.b).mod(p)
        if (x >= p || y >= p || (y * y).mod(p) != right) throw WrongComputer()
        val pub = KeyFactory.getInstance("EC").generatePublic(ECPublicKeySpec(ECPoint(x, y), curve))
        return KeyAgreement.getInstance("ECDH").run { init(mine); doPhase(pub, true); generateSecret() }
    }

    /** Ключи сеанса: к компьютеру и от него. */
    fun derive(psk: ByteArray, shared: ByteArray, hello: ByteArray, answer: ByteArray): Pair<ByteArray, ByteArray> {
        val prk = hmac(psk, "key".toByteArray(), shared, hello, answer)
        return hmac(prk, "c2s".toByteArray()) to hmac(prk, "s2c".toByteArray())
    }
}

/** Одно направление. Номер записи и есть nonce, поэтому порядок строгий, повтор не пройдёт. */
class Box(key: ByteArray) {
    private val spec = SecretKeySpec(key, "ChaCha20")
    // Имя в Android и имя в обычной Java (там идут тесты) разные.
    private val cipher = runCatching { Cipher.getInstance("ChaCha20/Poly1305/NoPadding") }.getOrElse { Cipher.getInstance("ChaCha20-Poly1305") }
    private var n = 0L
    private fun start(mode: Int, head: ByteArray) {
        cipher.init(mode, spec, IvParameterSpec(ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN).putInt(0).putLong(n++).array()))
        cipher.updateAAD(head)
    }
    fun seal(what: Int, body: ByteArray, off: Int = 0, len: Int = body.size): ByteArray {
        val out = ByteArray(4 + 1 + len + 16)
        val head = le32(len + 1)
        head.copyInto(out)
        start(Cipher.ENCRYPT_MODE, head)
        val plain = ByteArray(1 + len)
        plain[0] = what.toByte()
        System.arraycopy(body, off, plain, 1, len)
        cipher.doFinal(plain, 0, plain.size, out, 4)
        return out
    }
    fun open(head: ByteArray, body: ByteArray): ByteArray { start(Cipher.DECRYPT_MODE, head); return cipher.doFinal(body) }
}

fun le16(v: Int) = byteArrayOf(v.toByte(), (v shr 8).toByte())
fun le32(v: Int) = le16(v) + le16(v ushr 16)
fun le64(v: Long): ByteArray = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(v).array()
fun ByteArray.u8(i: Int) = this[i].toInt() and 255
fun ByteArray.u16(i: Int) = u8(i) or (u8(i + 1) shl 8)
fun ByteArray.i32(i: Int) = u16(i) or (u16(i + 2) shl 16)
fun ByteArray.i64(i: Int) = ByteBuffer.wrap(this, i, 8).order(ByteOrder.LITTLE_ENDIAN).long
fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
fun unhex(s: String): ByteArray? =
    if (s.length % 2 != 0 || s.any { it !in "0123456789abcdef" }) null else ByteArray(s.length / 2) { s.substring(it * 2, it * 2 + 2).toInt(16).toByte() }

class Msg(val what: Int, val raw: ByteArray) {
    val size get() = raw.size - 1
    fun body(): ByteArray = raw.copyOfRange(1, raw.size)
    fun text() = String(raw, 1, raw.size - 1, Charsets.UTF_8)
}

class Link(private val socket: Socket, pair: Boolean, id: ByteArray, psk: ByteArray) {
    private val input: InputStream
    private val output: OutputStream
    private val tx: Box
    private val rx: Box
    private val lock = Any()
    val host: String = socket.inetAddress.hostAddress ?: ""

    init {
        try {
            socket.tcpNoDelay = true
            socket.soTimeout = 10_000
            input = socket.getInputStream().buffered(65536)
            output = socket.getOutputStream()
            val me = KeyPairGenerator.getInstance("EC").run { initialize(ECGenParameterSpec("secp256r1")); generateKeyPair() }
            val nonce = ByteArray(16).also { SecureRandom().nextBytes(it) }
            val hello = "YVC1".toByteArray() + byteArrayOf(if (pair) 0 else 1) + id + Proto.point(me.public as ECPublicKey) + nonce
            output.write(hello)
            val head = exact(5)
            if (String(head, 0, 4, Charsets.ISO_8859_1) != "YVC1") throw WrongComputer()
            if (head[4] != 0.toByte()) throw UnknownPhone()
            val answer = head + exact(Proto.ANSWER - 5)
            val want = Proto.hmac(psk, "srv".toByteArray(), hello, answer.copyOf(Proto.ANSWER - 32))
            if (!MessageDigest.isEqual(want, answer.copyOfRange(Proto.ANSWER - 32, Proto.ANSWER))) throw WrongComputer()
            val keys = Proto.derive(psk, Proto.shared(me.private, answer.copyOfRange(5, 70)), hello, answer)
            output.write(Proto.hmac(psk, "cli".toByteArray(), hello, answer))
            tx = Box(keys.first)
            rx = Box(keys.second)
            socket.soTimeout = 35_000
        } catch (e: Throwable) {
            socket.close()
            throw e
        }
    }

    private fun exact(n: Int): ByteArray {
        val b = ByteArray(n)
        var got = 0
        while (got < n) {
            val k = input.read(b, got, n - got)
            if (k < 0) throw EOFException("Соединение закрыто")
            got += k
        }
        return b
    }
    fun send(what: Int, body: ByteArray = ByteArray(0), off: Int = 0, len: Int = body.size) =
        synchronized(lock) { output.write(tx.seal(what, body, off, len)) }
    fun recv(): Msg {
        val head = exact(4)
        val n = head.i32(0)
        if (n < 1 || n > MAX_BODY) throw IOException("Испорченная запись")
        return Msg(0, rx.open(head, exact(n + 16))).let { Msg(it.raw.u8(0), it.raw) }
    }
    fun wait(what: Int): Msg { while (true) recv().let { if (it.what == what) return it } }
    fun close() { runCatching { socket.close() } }
    /** Пинг своим потоком: компьютер отвечает, и обе стороны быстро узнают о пропавшей сети, даже если больше слать нечего. */
    fun keepAlive() {
        socket.soTimeout = SILENT_MS
        Thread({ runCatching { while (!socket.isClosed) { Thread.sleep(PING_MS); send(M.PING) } }; close() }, "link-ping").apply { isDaemon = true; start() }
    }

    companion object {
        fun open(factory: javax.net.SocketFactory, host: String, pair: Boolean, id: ByteArray, psk: ByteArray): Link {
            val s = factory.createSocket()
            try { s.connect(InetSocketAddress(host, PORT), 3000) } catch (e: Throwable) { s.close(); throw e }
            return Link(s, pair, id, psk)
        }
    }
}
