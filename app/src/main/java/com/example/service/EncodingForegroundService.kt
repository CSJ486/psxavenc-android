package com.example.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import com.example.MainActivity
import com.example.R
import com.example.nativebridge.PsxAvEncNative

/**
 * Foreground service keeping the CPU awake (PARTIAL_WAKE_LOCK) and showing real native progress
 * during long PS1 MDEC/ADPCM encodes and STR/XA conversions without crashing on Android 12+ background limits.
 */
class EncodingForegroundService : Service() {

    private var wakeLock: PowerManager.WakeLock? = null
    private var currentTitle: String = ""

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_START -> {
                val title = intent.getStringExtra(EXTRA_TITLE)
                    ?: getString(R.string.notif_title_encoding)
                val summary = intent.getStringExtra(EXTRA_SUMMARY)
                    ?: getString(R.string.status_encoding)
                currentTitle = title
                isServiceRunning = true
                activeTitle = title
                acquireWakeLock()
                val notification = buildNotification(title, summary, percentage = -1f)
                try {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                        startForeground(
                            NOTIFICATION_ID,
                            notification,
                            ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC,
                        )
                    } else {
                        startForeground(NOTIFICATION_ID, notification)
                    }
                } catch (_: Exception) {
                    // Gracefully degrade if OS restricts foreground elevation
                }
            }

            ACTION_UPDATE -> {
                val title = intent.getStringExtra(EXTRA_TITLE) ?: currentTitle.ifEmpty {
                    getString(R.string.notif_title_encoding)
                }
                val summary = intent.getStringExtra(EXTRA_SUMMARY)
                    ?: getString(R.string.status_encoding)
                val percentage = intent.getFloatExtra(EXTRA_PERCENTAGE, -1f)
                val nm = getSystemService(NotificationManager::class.java)
                nm?.notify(NOTIFICATION_ID, buildNotification(title, summary, percentage))
            }

            ACTION_CANCEL_ENCODE -> {
                if (PsxAvEncNative.isLoaded) {
                    PsxAvEncNative.nativeRequestCancel()
                }
                stopAndRelease()
            }

            ACTION_STOP -> {
                stopAndRelease()
            }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        isServiceRunning = false
        releaseWakeLock()
        super.onDestroy()
    }

    private fun stopAndRelease() {
        isServiceRunning = false
        releaseWakeLock()
        try {
            stopForeground(STOP_FOREGROUND_REMOVE)
        } catch (_: Exception) {
        }
        stopSelf()
    }

    private fun acquireWakeLock() {
        if (wakeLock?.isHeld == true) return
        val pm = getSystemService(PowerManager::class.java) ?: return
        wakeLock = pm.newWakeLock(
            PowerManager.PARTIAL_WAKE_LOCK,
            "PSXAVEncHD::NativeEncodeWakeLock",
        ).apply {
            setReferenceCounted(false)
            // Safety cap of 4 hours so wake lock can never leak indefinitely
            acquire(4L * 60L * 60L * 1000L)
        }
    }

    private fun releaseWakeLock() {
        wakeLock?.let {
            if (it.isHeld) {
                try {
                    it.release()
                } catch (_: Exception) {
                }
            }
        }
        wakeLock = null
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID,
                getString(R.string.notif_channel_name),
                NotificationManager.IMPORTANCE_LOW,
            ).apply {
                description = getString(R.string.notif_channel_desc)
            }
            val nm = getSystemService(NotificationManager::class.java)
            nm?.createNotificationChannel(channel)
        }
    }

    private fun buildNotification(title: String, summary: String, percentage: Float): Notification {
        return createNotification(this, title, summary, percentage)
    }

    companion object {
        private const val CHANNEL_ID = "psxavenc_encoding_channel"
        private const val NOTIFICATION_ID = 4201

        const val ACTION_START = "com.example.action.START_ENCODING"
        const val ACTION_UPDATE = "com.example.action.UPDATE_ENCODING"
        const val ACTION_STOP = "com.example.action.STOP_ENCODING"
        const val ACTION_CANCEL_ENCODE = "com.example.action.CANCEL_ENCODING"

        private const val EXTRA_TITLE = "extra_title"
        private const val EXTRA_SUMMARY = "extra_summary"
        private const val EXTRA_PERCENTAGE = "extra_percentage"

        @Volatile
        private var isServiceRunning: Boolean = false

        @Volatile
        private var activeTitle: String = "PSXAVEnc HD"

        private fun createNotification(
            context: Context,
            title: String,
            summary: String,
            percentage: Float,
        ): Notification {
            val launchIntent = Intent(context, MainActivity::class.java).apply {
                flags = Intent.FLAG_ACTIVITY_SINGLE_TOP
            }
            val contentPi = PendingIntent.getActivity(
                context,
                0,
                launchIntent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )

            val cancelIntent = Intent(context, EncodingForegroundService::class.java).apply {
                action = ACTION_CANCEL_ENCODE
            }
            val cancelPi = PendingIntent.getService(
                context,
                1,
                cancelIntent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )

            val builder = NotificationCompat.Builder(context, CHANNEL_ID)
                .setSmallIcon(R.drawable.ic_stat_psxavenc)
                .setContentTitle(title)
                .setContentText(summary)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(contentPi)
                .addAction(0, context.getString(R.string.notif_action_cancel), cancelPi)

            if (percentage >= 0f) {
                builder.setProgress(1000, (percentage.coerceIn(0f, 100f) * 10f).toInt(), false)
            } else {
                builder.setProgress(0, 0, true)
            }

            return builder.build()
        }

        fun start(context: Context, summary: String, title: String? = null) {
            val resolvedTitle = title ?: context.getString(R.string.notif_title_encoding)
            activeTitle = resolvedTitle
            val intent = Intent(context, EncodingForegroundService::class.java).apply {
                action = ACTION_START
                putExtra(EXTRA_TITLE, resolvedTitle)
                putExtra(EXTRA_SUMMARY, summary)
            }
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    context.startForegroundService(intent)
                } else {
                    context.startService(intent)
                }
            } catch (_: Exception) {
                // Safe guard against Android 12+ background start restrictions
            }
        }

        fun updateProgress(context: Context, summary: String, percentage: Float) {
            if (!isServiceRunning) return
            try {
                val nm = context.getSystemService(NotificationManager::class.java)
                nm?.notify(NOTIFICATION_ID, createNotification(context, activeTitle, summary, percentage))
            } catch (_: Exception) {
                // Non-fatal if notification permission was denied
            }
        }

        fun stop(context: Context) {
            if (!isServiceRunning) {
                try {
                    val nm = context.getSystemService(NotificationManager::class.java)
                    nm?.cancel(NOTIFICATION_ID)
                } catch (_: Exception) {
                }
                return
            }
            try {
                context.stopService(Intent(context, EncodingForegroundService::class.java))
            } catch (_: Exception) {
                try {
                    val intent = Intent(context, EncodingForegroundService::class.java).apply {
                        action = ACTION_STOP
                    }
                    context.startService(intent)
                } catch (_: Exception) {
                }
            }
        }
    }
}
