package dev.shelfkit.portable

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import dev.shelfkit.portable.ui.PortableScreen
import dev.shelfkit.portable.ui.PortableTheme

class MainActivity : ComponentActivity() {
    private val model: PortableViewModel by viewModels()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (savedInstanceState == null) openShared(intent)
        setContent { PortableTheme { PortableScreen(model) } }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        openShared(intent)
    }

    /** A picture shared from another app. */
    private fun openShared(intent: Intent) {
        if (intent.action != Intent.ACTION_SEND) return
        @Suppress("DEPRECATION")
        intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)?.let(model::openPhoto)
    }

    override fun onStop() {
        super.onStop()
        model.stopScan()
    }
}
