package inc.yvak.connect

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.ImageFormat
import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.util.Size
import android.view.Surface
import android.view.TextureView
import android.view.WindowManager
import com.google.zxing.BinaryBitmap
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader

/** Камера, которая ищет код привязки. Снимки никуда не пишутся. */
@SuppressLint("ViewConstructor", "MissingPermission")
class Scanner(c: Context, private val fail: () -> Unit, private val found: (PairCode) -> Unit) : TextureView(c), TextureView.SurfaceTextureListener {
    private var thread: HandlerThread? = null
    private var camera: CameraDevice? = null
    private var reader: ImageReader? = null
    private var size = Size(1280, 720)
    private var turn = 90
    @Volatile private var done = false

    init { surfaceTextureListener = this }
    override fun onSurfaceTextureUpdated(s: SurfaceTexture) {}
    override fun onSurfaceTextureSizeChanged(s: SurfaceTexture, w: Int, h: Int) = fit()
    override fun onSurfaceTextureDestroyed(s: SurfaceTexture): Boolean { stop(); return true }
    override fun onSurfaceTextureAvailable(s: SurfaceTexture, w: Int, h: Int) { runCatching { open(s) }.onFailure { fail() } }

    private fun open(s: SurfaceTexture) {
        val t = HandlerThread("camera").apply { start() }
        thread = t
        val h = Handler(t.looper)
        val cm = context.getSystemService(CameraManager::class.java)
        val id = cm.cameraIdList.firstOrNull { cm.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == CameraCharacteristics.LENS_FACING_BACK } ?: cm.cameraIdList.first()
        val info = cm.getCameraCharacteristics(id)
        turn = info.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
        size = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)!!.getOutputSizes(ImageFormat.YUV_420_888)
            .filter { it.width <= 1920 }.minBy { kotlin.math.abs(it.width * it.height - 1280 * 720) }
        s.setDefaultBufferSize(size.width, size.height)
        fit()
        val r = ImageReader.newInstance(size.width, size.height, ImageFormat.YUV_420_888, 2)
        reader = r
        r.setOnImageAvailableListener({ x ->
            x.acquireLatestImage()?.use { im ->
                if (done) return@use
                val p = im.planes[0]
                val b = ByteArray(p.buffer.remaining()).also { p.buffer.get(it) }
                val rows = (b.size / p.rowStride).coerceAtMost(im.height).let { if (b.size >= p.rowStride * (im.height - 1) + im.width) im.height else it }
                val full = if (b.size < p.rowStride * rows) b.copyOf(p.rowStride * rows) else b
                val src = PlanarYUVLuminanceSource(full, p.rowStride, rows, 0, 0, im.width, rows, false)
                val code = runCatching { PairCode.parse(QRCodeReader().decode(BinaryBitmap(HybridBinarizer(src))).text) }.getOrNull() ?: return@use
                done = true
                post { found(code) }
            }
        }, h)
        cm.openCamera(id, object : CameraDevice.StateCallback() {
            override fun onDisconnected(d: CameraDevice) = d.close()
            override fun onError(d: CameraDevice, e: Int) { d.close(); post { fail() } }
            override fun onOpened(d: CameraDevice) {
                camera = d
                val view = Surface(s)
                runCatching {
                    @Suppress("DEPRECATION")
                    d.createCaptureSession(listOf(view, r.surface), object : CameraCaptureSession.StateCallback() {
                        override fun onConfigureFailed(x: CameraCaptureSession) { post { fail() } }
                        override fun onConfigured(x: CameraCaptureSession) {
                            runCatching {
                                x.setRepeatingRequest(d.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                                    addTarget(view); addTarget(r.surface)
                                    set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE)
                                }.build(), null, h)
                            }
                        }
                    }, h)
                }
            }
        }, h)
    }
    /** Заполнить вид без искажений. Для вертикального телефона датчик повёрнут, это учитывает сама TextureView. */
    private fun fit() {
        if (width == 0 || height == 0) return
        @Suppress("DEPRECATION")
        val rot = context.getSystemService(WindowManager::class.java).defaultDisplay.rotation
        val m = Matrix()
        val w = width.toFloat(); val h = height.toFloat()
        val side = rot == Surface.ROTATION_90 || rot == Surface.ROTATION_270
        val pw = if (turn % 180 == 90) size.height.toFloat() else size.width.toFloat()
        val ph = if (turn % 180 == 90) size.width.toFloat() else size.height.toFloat()
        if (side) {
            val k = maxOf(h / pw, w / ph)
            m.setScale(k * pw / w, k * ph / h, w / 2, h / 2)
            m.postRotate(90f * (rot - 2), w / 2, h / 2)
        } else {
            val k = maxOf(w / pw, h / ph)
            m.setScale(k * pw / w, k * ph / h, w / 2, h / 2)
        }
        setTransform(m)
    }
    private fun stop() {
        done = true
        runCatching { camera?.close() }; camera = null
        reader?.close(); reader = null
        thread?.quitSafely(); thread = null
    }
}
