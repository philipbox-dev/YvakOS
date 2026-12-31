package inc.yvak.connect

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import org.json.JSONArray
import org.json.JSONObject
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Компьютер, с которым телефон привязан. id и key выдал компьютер, host - где видели в последний раз. */
data class Pc(val pc: String, val id: ByteArray, val key: ByteArray, val name: String, val host: String) {
    override fun equals(other: Any?) = other is Pc && other.pc == pc && other.name == name && other.host == host
    override fun hashCode() = pc.hashCode()
}

/** Ключи компьютеров лежат зашифрованными: ключ шифра живёт в хранилище Android и наружу не выходит. */
class Store(ctx: Context) {
    private val prefs = ctx.getSharedPreferences("pcs", Context.MODE_PRIVATE)

    private fun master(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getKey("pcs", null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(KeyGenParameterSpec.Builder("pcs", KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build())
            generateKey()
        }
    }

    fun load(): List<Pc> = runCatching {
        val b = Base64.decode(prefs.getString("pcs", null) ?: return emptyList(), Base64.NO_WRAP)
        val c = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.DECRYPT_MODE, master(), GCMParameterSpec(128, b, 0, 12)) }
        val a = JSONArray(String(c.doFinal(b, 12, b.size - 12)))
        List(a.length()) { i -> a.getJSONObject(i).run { Pc(getString("pc"), unhex(getString("id"))!!, unhex(getString("key"))!!, getString("name"), getString("host")) } }
    }.getOrDefault(emptyList())

    fun save(list: List<Pc>) {
        val a = JSONArray()
        list.forEach { a.put(JSONObject().put("pc", it.pc).put("id", it.id.hex()).put("key", it.key.hex()).put("name", it.name).put("host", it.host)) }
        val c = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, master()) }
        prefs.edit().putString("pcs", Base64.encodeToString(c.iv + c.doFinal(a.toString().toByteArray()), Base64.NO_WRAP)).apply()
    }

    fun flag(name: String, def: Boolean) = prefs.getBoolean("f.$name", def)
    fun setFlag(name: String, on: Boolean) = prefs.edit().putBoolean("f.$name", on).apply()
}
