package inc.yvak.connect

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.math.BigInteger
import java.security.KeyFactory
import java.security.spec.ECPrivateKeySpec

/** Те же числа, что в tests/test_link.cpp: обе стороны обязаны сойтись. */
class ProtoTest {
    private val answer = unhex("59564331000453332272552022e0f7033c30a63c68a45754bcc9e0eea6a676bbd0a2c05e17ae7a49bfe0a4b0057629628271f062c30bf52d9cca15995c58b4942552048e0869a3a8adb2b7bcc1c6cbd0d5dadfe4e9ee4d533f21ab86cf3f111244930148b809d45573035549a3989310e804d4c95a90")!!
    private val psk = ByteArray(32) { it.toByte() }
    private val mine = KeyFactory.getInstance("EC").generatePrivate(ECPrivateKeySpec(BigInteger(1, ByteArray(32) { (it * 7 + 1).toByte() }), Proto.curve))

    @Test fun sharedSecretIsStable() {
        val s = Proto.shared(mine, answer.copyOfRange(5, 70))
        assertEquals(32, s.size)
        assertEquals(s.hex(), Proto.shared(mine, answer.copyOfRange(5, 70)).hex())
    }
    @Test(expected = WrongComputer::class) fun rejectsPointOffCurve() { Proto.shared(mine, answer.copyOfRange(5, 70).also { it[40] = (it[40] + 1).toByte() }) }

    @Test fun recordsMatchKernel() {
        val c2s = unhex("dee2c0d9f9118548cf7a31143bb4c76fe8cd3170d06a904d43b684e8879d9f02")!!
        val text = "запись 0".toByteArray()
        val rec = Box(c2s).seal(text[0].toInt() and 255, text, 1, text.size - 1)
        assertEquals("0e0000008d3be94e67cf966b49c6b05e0d920308f0df7fed3348b19faf96e8c35759", rec.hex())
        val open = Box(c2s)
        assertEquals("запись 0", String(open.open(rec.copyOf(4), rec.copyOfRange(4, rec.size))))
        assertTrue(runCatching { open.open(rec.copyOf(4), rec.copyOfRange(4, rec.size)) }.isFailure)
    }
    @Test fun onlyHomeAddresses() {
        assertTrue(homeAddress("192.168.1.5") && homeAddress("10.0.2.2") && homeAddress("172.20.1.1"))
        assertFalse(homeAddress("8.8.8.8") || homeAddress("172.32.0.1") || homeAddress("192.168.1") || homeAddress("evil.com") || homeAddress("127.0.0.1"))
    }
}
