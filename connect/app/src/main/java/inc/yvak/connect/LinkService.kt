package inc.yvak.connect

import android.annotation.SuppressLint
import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.Uri
import android.net.wifi.WifiManager
import android.os.IBinder
import android.os.PowerManager
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification

/** Держит связь, пока приложение свёрнуто. Показ экрана и звука телефона Android разрешает только отсюда. */
class LinkService : Service() {
    override fun onBind(i: Intent?): IBinder? = null

    // Без них Android с погашенным экраном усыпляет процессор и Wi-Fi: пинг не уходит, связь рвётся, звук заикается.
    private val wake by lazy { getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "yvak:link").apply { setReferenceCounted(false) } }
    private val wifi by lazy {
        @Suppress("DEPRECATION")
        getSystemService(WifiManager::class.java).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "yvak:link").apply { setReferenceCounted(false) }
    }
    @SuppressLint("WakelockTimeout")
    override fun onCreate() { super.onCreate(); runCatching { wake.acquire(); wifi.acquire() } }

    override fun onStartCommand(i: Intent?, flags: Int, id: Int): Int {
        when (i?.action) {
            OFF -> { Hub.disconnect(); return START_NOT_STICKY }
            CAST_STOP -> { Cast.stop(); show(false) }
            CAST -> {
                show(true)
                @Suppress("DEPRECATION") val data = i.getParcelableExtra<Intent>("data")
                if (data != null) Cast.start(this, data, i.getBooleanExtra("screen", false), i.getBooleanExtra("sound", false))
            }
            else -> show(Cast.running)
        }
        return START_NOT_STICKY
    }
    override fun onTaskRemoved(i: Intent?) { if (!Cast.running && !Player.on) Hub.disconnect() }
    override fun onDestroy() {
        Cast.stop()
        runCatching { wifi.release() }
        runCatching { wake.release() }
        super.onDestroy()
    }

    private fun show(cast: Boolean) {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        fun act(a: String, n: Int) = PendingIntent.getService(this, n, Intent(this, LinkService::class.java).setAction(a), PendingIntent.FLAG_IMMUTABLE)
        val b = Notification.Builder(this, channel(this, "link", "Связь с компьютером", NotificationManager.IMPORTANCE_LOW))
            .setSmallIcon(R.drawable.ic_note).setContentTitle(Hub.current?.name ?: "Ывак Connect")
            .setContentText(if (cast) "Компьютер видит этот телефон" else "Подключено").setContentIntent(open).setOngoing(true)
        if (cast) b.addAction(Notification.Action.Builder(null, "Прекратить показ", act(CAST_STOP, 2)).build())
        b.addAction(Notification.Action.Builder(null, "Отключиться", act(OFF, 1)).build())
        val type = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE or if (cast) ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION else 0
        startForeground(1, b.build(), type)
    }

    companion object {
        private const val OFF = "off"; private const val CAST = "cast"; private const val CAST_STOP = "cast.stop"
        private fun channel(c: Context, id: String, name: String, level: Int): String {
            c.getSystemService(NotificationManager::class.java).createNotificationChannel(NotificationChannel(id, name, level))
            return id
        }
        fun start(c: Context) { runCatching { c.startForegroundService(Intent(c, LinkService::class.java)) } }
        fun stop(c: Context) { c.stopService(Intent(c, LinkService::class.java)) }
        fun cast(c: Activity, data: Intent, screen: Boolean, sound: Boolean) {
            c.startForegroundService(Intent(c, LinkService::class.java).setAction(CAST).putExtra("data", data).putExtra("screen", screen).putExtra("sound", sound))
        }
        fun castStop(c: Context) { if (Cast.running) c.startService(Intent(c, LinkService::class.java).setAction(CAST_STOP)) }
        fun fileCame(c: Context, name: String, uri: Uri, mime: String) {
            val open = Intent(Intent.ACTION_VIEW).setDataAndType(uri, mime).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            val n = Notification.Builder(c, channel(c, "files", "Файлы с компьютера", NotificationManager.IMPORTANCE_DEFAULT))
                .setSmallIcon(R.drawable.ic_note).setContentTitle(name).setContentText("Файл с компьютера").setAutoCancel(true)
                .setContentIntent(PendingIntent.getActivity(c, uri.hashCode(), open, PendingIntent.FLAG_IMMUTABLE)).build()
            c.getSystemService(NotificationManager::class.java).notify(uri.hashCode(), n)
        }
    }
}

/** Уведомления телефона на экране компьютера. Работает, только если человек сам дал доступ в настройках Android. */
class NoteListener : NotificationListenerService() {
    override fun onNotificationPosted(s: StatusBarNotification) {
        if (Hub.phase != Phase.ONLINE || s.packageName == packageName || s.isOngoing || !Hub.store.flag("notes", false)) return
        val n = s.notification
        if (n.flags and Notification.FLAG_GROUP_SUMMARY != 0 || n.visibility == Notification.VISIBILITY_SECRET) return
        val app = runCatching { packageManager.getApplicationLabel(packageManager.getApplicationInfo(s.packageName, 0)).toString() }.getOrDefault("")
        val title = n.extras.getCharSequence(Notification.EXTRA_TITLE)?.toString().orEmpty()
        val text = n.extras.getCharSequence(Notification.EXTRA_TEXT)?.toString().orEmpty()
        if (title.isNotEmpty() || text.isNotEmpty()) Hub.note(listOf(app, title).filter { it.isNotEmpty() }.distinct().joinToString(": "), text)
    }
}
