package dev.shelfkit.portable.core

/**
 * ECO chain-code compression, the format the tag decodes. A port of `compress_bwry` in
 * ShelfKit-Server/shelfkit/eco.py (which explains the format) that must give the same bytes:
 * EcoTest compares the two.
 */
object Eco {
    private const val RING = 32
    private const val A = 0
    private const val B = 1
    private const val C = 2

    /** Panel codes of the ink colours, in the file's palette order: black, red, yellow. */
    private val INKS = byteArrayOf(Panel.BLACK, Panel.RED, Panel.YELLOW)

    private class Items {
        var kind = ByteArray(1024)
        var delta = IntArray(1024)
        var extra = IntArray(1024)
        var size = 0
        val codes = StringBuilder()

        fun add(k: Int, d: Int, e: Int) {
            if (size == kind.size) {
                kind = kind.copyOf(size * 2)
                delta = delta.copyOf(size * 2)
                extra = extra.copyOf(size * 2)
            }
            kind[size] = k.toByte()
            delta[size] = d
            extra[size++] = e
        }
    }

    private class Bits {
        private var buf = ByteArray(4096)
        private var n = 0

        fun put(value: Int, count: Int) {
            for (i in count - 1 downTo 0) {
                if (n ushr 3 == buf.size) buf = buf.copyOf(buf.size * 2)
                if ((value ushr i) and 1 != 0) {
                    buf[n ushr 3] = (buf[n ushr 3].toInt() or (0x80 ushr (n and 7))).toByte()
                }
                n++
            }
        }

        /** Bijective base 2^alpha, most significant digit first; a 1 marks the last digit. */
        fun varint(value: Int, alpha: Int) {
            val base = 1 shl alpha
            val digits = IntArray(32)
            var k = 0
            var v = value
            while (v > 0) {
                val d = (v - 1) % base + 1
                digits[k++] = d
                v = (v - d) / base
            }
            while (k-- > 0) put((if (k == 0) base else 0) or (digits[k] - 1), alpha + 1)
        }

        fun bytes(): ByteArray = buf.copyOf((n + 7) / 8)
    }

    /** @param native one panel code per pixel in the 480 x 800 scan ([Panel.toNative]). */
    fun compress(native: ByteArray, width: Int = Panel.HEIGHT, height: Int = Panel.WIDTH): ByteArray {
        require(native.size == width * height)
        val tables = INKS.map { items(outline(native, it), width) }
        return (1..4).map { encode(tables, it, width, height) }.minBy { it.size }
    }

    /** 1 where this ink starts or stops in raster order. */
    private fun outline(codes: ByteArray, ink: Byte): ByteArray {
        var before = 0
        return ByteArray(codes.size) { i ->
            val on = if (codes[i] == ink) 1 else 0
            (on xor before).also { before = on }.toByte()
        }
    }

    private fun items(b: ByteArray, w: Int): Items {
        val out = Items()
        val last = HashMap<String, Int>()
        val code = StringBuilder()
        val n = b.size
        var previous = -1
        var index = 0
        for (i in 0 until n) {
            if (b[i].toInt() == 0) continue
            b[i] = 0
            code.setLength(0)
            var j = i
            while (true) {
                val k = j + w
                if (k < n && b[k].toInt() != 0) {
                    j = k
                    code.append('0')
                } else if (k - 1 < n && b[k - 1].toInt() != 0) {
                    j = k - 1
                    code.append('1')
                } else if (k + 1 < n && b[k + 1].toInt() != 0) {
                    j = k + 1
                    code.append('2')
                } else {
                    break
                }
                b[j] = 0
            }
            val delta = if (previous < 0) i + 1 else i - previous
            previous = i
            if (code.isEmpty()) {
                out.add(A, delta, 0)
            } else {
                val key = code.toString()
                val seen = last[key]
                if (seen != null && index - seen <= RING) {
                    out.add(B, delta, index - seen)
                } else {
                    out.add(C, delta, key.length)
                    out.codes.append(key)
                }
                last[key] = index
            }
            index++
        }
        return out
    }

    private fun encode(tables: List<Items>, alpha: Int, w: Int, h: Int): ByteArray {
        val bits = Bits()
        bits.put(alpha - 1, 2)
        bits.varint(w, alpha)
        bits.varint(h, alpha)
        val counts = IntArray(3)
        for (t in tables) for (i in 0 until t.size) counts[t.kind[i].toInt()]++
        val most = (A..C).maxBy { counts[it] }              // the first one wins a tie
        if (most == A) bits.put(0, 1) else bits.put(if (most == B) 2 else 3, 2)
        bits.varint(tables.size, alpha)
        for (t in tables) bits.varint(t.size + 1, alpha)
        val second = if (most == A) B else A
        for (t in tables) {
            for (i in 0 until t.size) {
                val k = t.kind[i].toInt()
                if (k == most) bits.put(0, 1) else bits.put(if (k == second) 2 else 3, 2)
                bits.varint(t.delta[i], alpha)
                if (k != A) bits.varint(t.extra[i], alpha)
            }
        }
        for (t in tables) chainCodes(bits, t.codes, alpha)
        return bits.bytes()
    }

    private enum class Context { OTHER, ZERO, RUN }

    private fun chainCodes(bits: Bits, cc: CharSequence, alpha: Int) {
        val shortest = alpha + 3
        var context = Context.OTHER
        var i = 0
        while (i < cc.length) {
            val s = cc[i]
            if (s == '0' && context == Context.OTHER) {
                var end = i
                while (end < cc.length && cc[end] == '0') end++
                if (end - i > shortest) {
                    bits.put(2, 2)
                    bits.varint(end - i - shortest, alpha)
                    context = Context.RUN
                    i = end
                    continue
                }
            }
            when (context) {
                Context.ZERO -> if (s == '0') bits.put(0, 1) else bits.put(if (s == '1') 2 else 3, 2)
                Context.RUN -> bits.put(if (s == '1') 0 else 1, 1)      // a 0 cannot follow a run
                Context.OTHER -> if (s == '0') bits.put(0, 1) else bits.put(if (s == '1') 6 else 7, 3)
            }
            context = if (s == '0') Context.ZERO else Context.OTHER
            i++
        }
    }
}
