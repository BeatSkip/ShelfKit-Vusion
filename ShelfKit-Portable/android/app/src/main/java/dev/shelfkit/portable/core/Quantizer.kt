package dev.shelfkit.portable.core

/** Reduces a picture to the panel's four colours. */
object Quantizer {
    /** @param argb 800 x 480 opaque pixels; returns one panel code per pixel. */
    fun quantize(argb: IntArray, dither: Boolean): ByteArray {
        require(argb.size == Panel.PIXELS)
        return if (dither) floydSteinberg(argb) else ByteArray(argb.size) { i ->
            val c = argb[i]
            nearest((c shr 16) and 255, (c shr 8) and 255, c and 255).toByte()
        }
    }

    private fun nearest(r: Int, g: Int, b: Int): Int {
        var best = 0
        var bestDistance = Int.MAX_VALUE
        for (k in 0 until 4) {
            val c = Panel.COLORS[k]
            val dr = r - ((c shr 16) and 255)
            val dg = g - ((c shr 8) and 255)
            val db = b - (c and 255)
            val d = dr * dr + dg * dg + db * db
            if (d < bestDistance) {
                bestDistance = d
                best = k
            }
        }
        return best
    }

    private fun floydSteinberg(argb: IntArray): ByteArray {
        val w = Panel.WIDTH
        val out = ByteArray(argb.size)
        // errors in 1/16ths, three channels, one spare pixel on each side
        var here = IntArray((w + 2) * 3)
        var below = IntArray((w + 2) * 3)
        val v = IntArray(3)
        for (y in 0 until Panel.HEIGHT) {
            for (x in 0 until w) {
                val c = argb[y * w + x]
                for (ch in 0 until 3) {
                    val error = here[(x + 1) * 3 + ch]
                    v[ch] = (((c shr (16 - 8 * ch)) and 255) + (error shr 4)).coerceIn(0, 255)
                }
                val k = nearest(v[0], v[1], v[2])
                out[y * w + x] = k.toByte()
                for (ch in 0 until 3) {
                    val e = v[ch] - ((Panel.COLORS[k] shr (16 - 8 * ch)) and 255)
                    here[(x + 2) * 3 + ch] += e * 7
                    below[x * 3 + ch] += e * 3
                    below[(x + 1) * 3 + ch] += e * 5
                    below[(x + 2) * 3 + ch] += e
                }
            }
            val done = here
            here = below
            below = done
            below.fill(0)
        }
        return out
    }
}
