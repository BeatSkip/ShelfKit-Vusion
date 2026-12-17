package dev.shelfkit.portable.core

import java.util.UUID

/** The tag's Bluetooth service; described in ShelfKit-Portable/PROTOCOL.md. */
object Protocol {
    private fun uuid(n: Int): UUID = UUID.fromString("5348454c-464b-4954-8000-%012x".format(n))

    val SERVICE: UUID = uuid(1)
    val INFO: UUID = uuid(2)
    val MESSAGE: UUID = uuid(3)
    val STATUS: UUID = uuid(4)
    val CLIENT_CONFIG: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    const val MTU = 247
    const val VERSION = 1
    const val COMPANY_ID = 0xFFFF

    private const val IMG_BEGIN = 1
    private const val IMG_CHUNK = 2
    private const val IMG_END = 3
    private const val IMG_ZCHUNK = 11
    private const val IMG_ZEND = 12
    private const val HEADER = 4

    /**
     * The messages that put a picture on the tag, in order.
     *
     * @param upright one panel code per pixel, 800 x 480
     * @param ecoMax the largest compressed file the tag can hold; bigger ones go uncompressed
     * @param maxMessage bytes that fit in one write (MTU - 3)
     */
    fun imageMessages(upright: ByteArray, ecoMax: Int, maxMessage: Int): List<ByteArray> {
        require(maxMessage > HEADER)
        val native = Panel.toNative(upright)
        val packed = Eco.compress(native)
        val out = mutableListOf(byteArrayOf(IMG_BEGIN.toByte()))
        if (packed.size <= ecoMax) {
            chunks(out, IMG_ZCHUNK, 0, packed, maxMessage)
            out += byteArrayOf(IMG_ZEND.toByte(), 0, packed.size.toByte(), (packed.size shr 8).toByte())
        } else {
            val frame = Panel.pack(native)
            val half = frame.size / 2
            chunks(out, IMG_CHUNK, 0, frame.copyOfRange(0, half), maxMessage)
            chunks(out, IMG_CHUNK, 1, frame.copyOfRange(half, frame.size), maxMessage)
        }
        out += byteArrayOf(IMG_END.toByte())
        return out
    }

    private fun chunks(out: MutableList<ByteArray>, op: Int, plane: Int, data: ByteArray, maxMessage: Int) {
        val room = maxMessage - HEADER
        for (offset in data.indices step room) {
            val n = minOf(room, data.size - offset)
            val m = ByteArray(HEADER + n)
            m[0] = op.toByte()
            m[1] = plane.toByte()
            m[2] = offset.toByte()
            m[3] = (offset shr 8).toByte()
            data.copyInto(m, HEADER, offset, offset + n)
            out += m
        }
    }
}

private fun ByteArray.u8(i: Int) = this[i].toInt() and 255
private fun ByteArray.u16(i: Int) = u8(i) or (u8(i + 1) shl 8)

/** The tag types of the fleet that have a Bluetooth firmware. */
fun boardName(id: Int): String = when (id) {
    0x13 -> "Ganymede"
    else -> "Tag type %02X".format(id)
}

/** What an advertisement says: which tag this is. */
data class TagAdvert(val board: Int, val node: Int) {
    val name get() = "%s-%04X".format(boardName(board), node)

    companion object {
        fun parse(manufacturerData: ByteArray?): TagAdvert? {
            val d = manufacturerData ?: return null
            if (d.size < 5 || d[0] != 'S'.code.toByte() || d[1] != 'K'.code.toByte()) return null
            return TagAdvert(d.u8(2), d.u16(3))
        }
    }
}

data class TagInfo(
    val protocol: Int, val board: Int, val node: Int, val firmware: String,
    val width: Int, val height: Int, val colours: Int,
    val millivolts: Int, val celsius: Int, val ecoMax: Int,
) {
    companion object {
        fun parse(d: ByteArray): TagInfo? {
            if (d.size < 19) return null
            return TagInfo(
                protocol = d.u8(0), board = d.u8(1), node = d.u16(2),
                firmware = "${d.u8(4)}.${d.u8(5)}.${d.u8(6)}-${d.u16(7)}",
                width = d.u16(9), height = d.u16(11), colours = d.u8(13),
                millivolts = d.u16(14), celsius = d[16].toInt(), ecoMax = d.u16(17),
            )
        }
    }
}

data class TagStatus(val phase: Phase, val result: Result, val refreshSeconds: Float) {
    enum class Phase { IDLE, RECEIVING, REFRESHING }
    enum class Result { NONE, REJECTED, SHOWN, PANEL_TIMEOUT }

    companion object {
        fun parse(d: ByteArray): TagStatus? {
            if (d.size < 4) return null
            return TagStatus(
                phase = Phase.entries.getOrElse(d.u8(0)) { Phase.IDLE },
                result = when (d.u8(1)) {
                    0 -> Result.REJECTED
                    1 -> Result.SHOWN
                    2 -> Result.PANEL_TIMEOUT
                    else -> Result.NONE
                },
                refreshSeconds = d.u16(2) / 10f,
            )
        }
    }
}
