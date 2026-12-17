package dev.shelfkit.portable.core

import java.util.zip.GZIPInputStream
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The expected bytes come from the server's encoder: tools/make_vectors.py. */
class CoreTest {
    private val cases = listOf("blank", "shapes", "noise")

    private fun vector(name: String): ByteArray =
        GZIPInputStream(javaClass.getResourceAsStream("/$name.gz")!!).use { it.readBytes() }

    @Test fun frameMatchesTheServer() = cases.forEach {
        assertArrayEquals(it, vector("$it.frame"), Panel.pack(Panel.toNative(vector("$it.codes"))))
    }

    @Test fun compressionMatchesTheServer() = cases.forEach {
        assertArrayEquals(it, vector("$it.eco"), Eco.compress(Panel.toNative(vector("$it.codes"))))
    }

    private fun joined(messages: List<ByteArray>, op: Int, plane: Int): ByteArray {
        var out = ByteArray(0)
        for (m in messages.filter { it[0].toInt() == op && it[1].toInt() == plane }) {
            val offset = (m[2].toInt() and 255) or ((m[3].toInt() and 255) shl 8)
            assertEquals("chunks in order", out.size, offset)
            out += m.copyOfRange(4, m.size)
        }
        return out
    }

    @Test fun compressedPictureBecomesOrderedMessages() {
        val messages = Protocol.imageMessages(vector("shapes.codes"), ecoMax = 16384, maxMessage = 244)
        val packed = vector("shapes.eco")
        assertArrayEquals(byteArrayOf(1), messages.first())
        assertArrayEquals(byteArrayOf(3), messages.last())
        assertArrayEquals(byteArrayOf(12, 0, packed.size.toByte(), (packed.size shr 8).toByte()), messages[messages.size - 2])
        assertTrue(messages.all { it.size <= 244 })
        assertArrayEquals(packed, joined(messages, 11, 0))
    }

    @Test fun tooComplexPictureGoesUncompressed() {
        val messages = Protocol.imageMessages(vector("noise.codes"), ecoMax = 100, maxMessage = 20)
        assertArrayEquals(vector("noise.frame"), joined(messages, 2, 0) + joined(messages, 2, 1))
        assertEquals(48000, joined(messages, 2, 0).size)
        assertTrue(messages.none { it[0].toInt() == 12 })
    }

    @Test fun pureColoursSurviveQuantizing() {
        val argb = IntArray(Panel.PIXELS) { Panel.COLORS[it % 4] }
        for (dither in listOf(false, true)) {
            assertArrayEquals(ByteArray(Panel.PIXELS) { (it % 4).toByte() }, Quantizer.quantize(argb, dither))
        }
    }

    @Test fun ditheringKeepsTheAverage() {
        val codes = Quantizer.quantize(IntArray(Panel.PIXELS) { 0xFF808080.toInt() }, dither = true)
        for (channel in listOf(16, 8, 0)) {
            val mean = codes.sumOf { (Panel.COLORS[it.toInt()] shr channel) and 255 } / codes.size.toDouble()
            assertEquals(128.0, mean, 4.0)
        }
    }

    @Test fun parsesWhatTheTagSends() {
        val advert = TagAdvert.parse(byteArrayOf('S'.code.toByte(), 'K'.code.toByte(), 0x13, 0x87.toByte(), 0x6C))
        assertEquals("Ganymede-6C87", advert!!.name)
        assertNull(TagAdvert.parse(byteArrayOf(1, 2, 3, 4, 5)))

        val info = TagInfo.parse(byteArrayOf(1, 0x13, 0x87.toByte(), 0x6C, 1, 1, 1, 72, 0, 0x20, 3, 0xE0.toByte(), 1, 4,
            0x00, 0x0D, -3, 0, 0x40, 0))!!
        assertEquals("1.1.1-72", info.firmware)
        assertEquals(listOf(800, 480, 3328, -3, 16384), listOf(info.width, info.height, info.millivolts, info.celsius, info.ecoMax))

        val status = TagStatus.parse(byteArrayOf(0, 1, 0xC9.toByte(), 0, 0, 0, 0, 0))!!
        assertEquals(TagStatus.Result.SHOWN, status.result)
        assertEquals(20.1f, status.refreshSeconds, 0.01f)
    }
}
