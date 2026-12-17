package dev.shelfkit.portable.core

/** The 7.4" black/white/yellow/red panel of a Ganymede tag. */
object Panel {
    const val WIDTH = 800
    const val HEIGHT = 480
    const val PIXELS = WIDTH * HEIGHT
    const val FRAME_BYTES = PIXELS / 4

    const val BLACK: Byte = 0
    const val WHITE: Byte = 1
    const val YELLOW: Byte = 2
    const val RED: Byte = 3

    /** ARGB per panel code; the encoder picks the nearest of these. */
    val COLORS = intArrayOf(0xFF000000.toInt(), 0xFFFFFFFF.toInt(), 0xFFFFFF00.toInt(), 0xFFFF0000.toInt())

    /**
     * The tag scans 480 x 800: an upright picture is turned 90 degrees clockwise, its left edge
     * becoming row 0 (`bwry_native` in the server's png2epd.py).
     */
    fun toNative(upright: ByteArray): ByteArray {
        require(upright.size == PIXELS)
        val out = ByteArray(PIXELS)
        var i = 0
        for (column in 0 until WIDTH) {
            var from = (HEIGHT - 1) * WIDTH + column
            repeat(HEIGHT) {
                out[i++] = upright[from]
                from -= WIDTH
            }
        }
        return out
    }

    /** Four pixels per byte, the first in the top bits. */
    fun pack(codes: ByteArray): ByteArray = ByteArray(codes.size / 4) { i ->
        val p = i * 4
        ((codes[p].toInt() shl 6) or (codes[p + 1].toInt() shl 4) or
            (codes[p + 2].toInt() shl 2) or codes[p + 3].toInt()).toByte()
    }
}
