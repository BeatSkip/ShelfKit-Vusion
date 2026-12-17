package dev.shelfkit.portable.ui

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ImageDecoder
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.Typeface
import android.net.Uri
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.text.TextUtils
import dev.shelfkit.portable.core.Panel
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

enum class Ground(val label: String, val back: Int, val ink: Int, val code: Byte) {
    WHITE("White", Color.WHITE, Color.BLACK, Panel.WHITE),
    YELLOW("Yellow", Color.YELLOW, Color.BLACK, Panel.YELLOW),
    RED("Red", Color.RED, Color.WHITE, Panel.RED),
    BLACK("Black", Color.BLACK, Color.WHITE, Panel.BLACK),
}

data class Sign(val name: String, val headline: String, val detail: String, val ground: Ground)

enum class Fit(val label: String) { FILL("Fill"), WHOLE("Whole photo") }

/** Draws what goes on the tag, 800 x 480. */
object SignRenderer {
    private const val MARGIN = 44
    private const val LINE_SPACING = 0.92f

    private fun textPaint(color: Int, size: Float, weight: Int) = TextPaint().apply {
        this.color = color
        textSize = size
        typeface = Typeface.create(Typeface.SANS_SERIF, weight, false)
        isAntiAlias = false             // the panel has no greys: smooth edges would turn ragged
        isSubpixelText = true
    }

    private fun layout(text: String, paint: TextPaint, width: Int, lines: Int) =
        StaticLayout.Builder.obtain(text, 0, text.length, paint, width)
            .setAlignment(Layout.Alignment.ALIGN_NORMAL)
            .setIncludePad(false)
            .setLineSpacing(0f, LINE_SPACING)
            .setMaxLines(lines)
            .setEllipsize(TextUtils.TruncateAt.END)
            .build()

    /** The biggest size at which every word stays whole and all lines fit. */
    private fun largest(text: String, color: Int, width: Int, height: Int): StaticLayout {
        var size = 190f
        while (size > 40f) {
            val paint = textPaint(color, size, 800)
            if (text.split(' ', '\n').all { paint.measureText(it) <= width }) {
                val l = layout(text, paint, width, 100)
                if (l.height <= height) return l
            }
            size -= 4f
        }
        val paint = textPaint(color, 40f, 800)
        return layout(text, paint, width, max(1, (height / (paint.fontSpacing * LINE_SPACING)).toInt()))
    }

    fun sign(sign: Sign): Bitmap {
        val bitmap = Bitmap.createBitmap(Panel.WIDTH, Panel.HEIGHT, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val ink = sign.ground.ink
        canvas.drawColor(sign.ground.back)
        val width = Panel.WIDTH - 2 * MARGIN
        var top = MARGIN
        var bottom = Panel.HEIGHT - MARGIN

        fun draw(l: StaticLayout, y: Int) {
            canvas.save()
            canvas.translate(MARGIN.toFloat(), y.toFloat())
            l.draw(canvas)
            canvas.restore()
        }

        if (sign.name.isNotBlank()) {
            val l = layout(sign.name.trim(), textPaint(ink, 34f, 500), width, 1)
            draw(l, top)
            top += l.height + 14
            val line = Paint().apply { color = ink }
            canvas.drawRect(MARGIN.toFloat(), top.toFloat(), (MARGIN + width).toFloat(), top + 4f, line)
            top += 4 + 22
        }
        if (sign.detail.isNotBlank()) {
            val l = layout(sign.detail.trim(), textPaint(ink, 48f, 500), width, 2)
            bottom -= l.height
            draw(l, bottom)
            bottom -= 18
        }
        if (sign.headline.isNotBlank()) {
            draw(largest(sign.headline.trim(), ink, width, bottom - top), top)
        }
        return bitmap
    }

    fun loadPhoto(context: Context, uri: Uri): Bitmap =
        ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, uri)) { decoder, info, _ ->
            decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
            val w = info.size.width
            val h = info.size.height
            val scale = max(Panel.WIDTH.toFloat() / w, Panel.HEIGHT.toFloat() / h)
            if (scale < 1f) {
                decoder.setTargetSize(max(1, (w * scale).roundToInt()), max(1, (h * scale).roundToInt()))
            }
        }

    fun photo(source: Bitmap, fit: Fit): Bitmap {
        val bitmap = Bitmap.createBitmap(Panel.WIDTH, Panel.HEIGHT, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        canvas.drawColor(Color.WHITE)
        val sx = Panel.WIDTH.toFloat() / source.width
        val sy = Panel.HEIGHT.toFloat() / source.height
        val scale = if (fit == Fit.FILL) max(sx, sy) else min(sx, sy)
        val w = (source.width * scale).roundToInt()
        val h = (source.height * scale).roundToInt()
        val x = (Panel.WIDTH - w) / 2
        val y = (Panel.HEIGHT - h) / 2
        canvas.drawBitmap(source, null, Rect(x, y, x + w, y + h), Paint(Paint.FILTER_BITMAP_FLAG))
        return bitmap
    }

    fun pixels(bitmap: Bitmap) = IntArray(Panel.PIXELS).also {
        bitmap.getPixels(it, 0, Panel.WIDTH, 0, 0, Panel.WIDTH, Panel.HEIGHT)
    }

    /** The colours as the ink really looks, which is duller than a phone's screen. */
    private val INK = intArrayOf(0xFF1E1E1D.toInt(), 0xFFE8E9E3.toInt(), 0xFFE2B714.toInt(), 0xFFB5261E.toInt())

    fun inkColor(ground: Ground) = INK[ground.code.toInt()]

    fun preview(codes: ByteArray): Bitmap = Bitmap.createBitmap(
        IntArray(codes.size) { INK[codes[it].toInt()] }, Panel.WIDTH, Panel.HEIGHT, Bitmap.Config.ARGB_8888,
    )
}
