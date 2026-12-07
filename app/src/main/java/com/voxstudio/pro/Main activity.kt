package com.voxstudio.pro

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.media.MediaPlayer
import android.os.Build
import android.os.Bundle
import android.os.Environment
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import kotlinx.coroutines.delay
import java.io.File
import java.util.Locale

data class AudioEndpoint(val id: Int, val label: String, val type: Int)

object NativeAudioBridge {
    init {
        System.loadLibrary("voxstudio")
    }

    external fun startEngine(inId: Int, outId: Int): Boolean
    external fun stopEngine()
    external fun switchDevices(inId: Int, outId: Int): Boolean
    external fun getLatencyMs(): Double
    external fun startRecording(wavPath: String): Boolean
    external fun stopRecording()
    external fun setParam(id: Int, value: Float)
    external fun getTelemetry(): FloatArray

    fun listInputs(context: Context): List<AudioEndpoint> {
        val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        val list = mutableListOf(AudioEndpoint(0, "System Default Mic", 0))
        am.getDevices(AudioManager.GET_DEVICES_INPUTS).forEach { d ->
            list.add(AudioEndpoint(d.id, "${d.productName} (${typeName(d.type)})", d.type))
        }
        return list
    }

    fun listOutputs(context: Context): List<AudioEndpoint> {
        val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        val list = mutableListOf(AudioEndpoint(0, "System Default Output", 0))
        am.getDevices(AudioManager.GET_DEVICES_OUTPUTS).forEach { d ->
            list.add(AudioEndpoint(d.id, "${d.productName} (${typeName(d.type)})", d.type))
        }
        return list
    }

    fun routeCommunicationIfNeeded(context: Context, outDeviceId: Int) {
        val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            if (outDeviceId == 0) {
                am.clearCommunicationDevice()
                return
            }
            val target = am.availableCommunicationDevices.firstOrNull { it.id == outDeviceId }
            if (target != null) am.setCommunicationDevice(target)
            else am.clearCommunicationDevice()
        }
    }

    fun registerHotplug(context: Context, onChanged: () -> Unit): AudioDeviceCallback {
        val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        val cb = object : AudioDeviceCallback() {
            override fun onAudioDevicesAdded(addedDevices: Array<out AudioDeviceInfo>?) = onChanged()
            override fun onAudioDevicesRemoved(removedDevices: Array<out AudioDeviceInfo>?) = onChanged()
        }
        am.registerAudioDeviceCallback(cb, null)
        return cb
    }

    private fun typeName(type: Int): String = when (type) {
        AudioDeviceInfo.TYPE_BUILTIN_MIC -> "Built-in Mic"
        AudioDeviceInfo.TYPE_BUILTIN_SPEAKER -> "Speaker"
        AudioDeviceInfo.TYPE_WIRED_HEADSET -> "Wired Headset"
        AudioDeviceInfo.TYPE_WIRED_HEADPHONES -> "Wired Headphones"
        AudioDeviceInfo.TYPE_USB_DEVICE, AudioDeviceInfo.TYPE_USB_HEADSET -> "USB Audio"
        AudioDeviceInfo.TYPE_BLUETOOTH_SCO -> "Bluetooth SCO"
        AudioDeviceInfo.TYPE_BLUETOOTH_A2DP -> "Bluetooth A2DP"
        AudioDeviceInfo.TYPE_BLE_HEADSET -> "BLE Headset"
        else -> "Audio Device"
    }
}

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme(colorScheme = darkColorScheme(
                background = Color(0xFF0A0C12),
                surface = Color(0xFF131722),
                primary = Color(0xFF7C3AED),
                secondary = Color(0xFF06B6D4)
            )) {
                VoxStudioScreen()
            }
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        NativeAudioBridge.stopEngine()
    }
}

private val NOTES = arrayOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
private fun midiName(m: Int) = if (m < 0) "--" else "${NOTES[m % 12]}${(m / 12) - 1}"

@Composable
fun VoxStudioScreen() {
    val ctx = LocalContext.current
    var hasMicPerm by remember {
        mutableStateOf(ContextCompat.checkSelfPermission(ctx, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED)
    }
    val permLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        hasMicPerm = granted
    }

    var isRunning by remember { mutableStateOf(false) }
    var isMonitoring by remember { mutableStateOf(false) }
    var isRecording by remember { mutableStateOf(false) }
    var beatOn by remember { mutableStateOf(false) }
    var latencyText by remember { mutableStateOf("Engine Idle") }
    var lastWavPath by remember { mutableStateOf<String?>(null) }

    var inputs by remember { mutableStateOf(NativeAudioBridge.listInputs(ctx)) }
    var outputs by remember { mutableStateOf(NativeAudioBridge.listOutputs(ctx)) }
    var selectedIn by remember { mutableIntStateOf(0) }
    var selectedOut by remember { mutableIntStateOf(0) }
    var activeTab by remember { mutableIntStateOf(0) }

    var inPeak by remember { mutableFloatStateOf(0f) }
    var outPeak by remember { mutableFloatStateOf(0f) }
    var pitchText by remember { mutableStateOf("-- -> --") }

    DisposableEffect(Unit) {
        val cb = NativeAudioBridge.registerHotplug(ctx) {
            inputs = NativeAudioBridge.listInputs(ctx)
            outputs = NativeAudioBridge.listOutputs(ctx)
        }
        onDispose {
            val am = ctx.getSystemService(Context.AUDIO_SERVICE) as AudioManager
            am.unregisterAudioDeviceCallback(cb)
        }
    }

    LaunchedEffect(isRunning) {
        while (isRunning) {
            val t = NativeAudioBridge.getTelemetry()
            inPeak = t[0]
            outPeak = t[1]
            val d = t[2].toInt()
            val s = t[3].toInt()
            pitchText = if (d >= 0) "${midiName(d)} -> ${midiName(s)}" else "-- -> --"
            delay(50)
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Color(0xFF0A0C12))
            .padding(12.dp)
    ) {
        Surface(shape = RoundedCornerShape(14.dp), color = Color(0xFF131722), modifier = Modifier.fillMaxWidth()) {
            Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                    Column {
                        Text("VoxStudio Native", fontSize = 18.sp, fontWeight = FontWeight.Bold, color = Color.White)
                        Text(latencyText, fontSize = 11.sp, color = Color(0xFF06B6D4))
                    }
                    Text(pitchText, fontSize = 18.sp, fontWeight = FontWeight.ExtraBold, color = Color(0xFF06B6D4))
                }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(
                        modifier = Modifier.weight(1f),
                        onClick = {
                            if (!hasMicPerm) {
                                permLauncher.launch(Manifest.permission.RECORD_AUDIO)
                            } else if (!isRunning) {
                                NativeAudioBridge.routeCommunicationIfNeeded(ctx, selectedOut)
                                if (NativeAudioBridge.startEngine(selectedIn, selectedOut)) {
                                    isRunning = true
                                    latencyText = String.format(Locale.US, "Oboe Low-Latency • %.1f ms", NativeAudioBridge.getLatencyMs())
                                }
                            } else {
                                NativeAudioBridge.stopEngine()
                                isRunning = false
                                isMonitoring = false
                                isRecording = false
                                latencyText = "Engine Stopped"
                            }
                        }
                    ) { Text(if (isRunning) "Stop" else "Start") }

                    OutlinedButton(
                        modifier = Modifier.weight(1f),
                        enabled = isRunning,
                        onClick = {
                            isMonitoring = !isMonitoring
                            NativeAudioBridge.setParam(2, if (isMonitoring) 1f else 0f)
                        }
                    ) { Text(if (isMonitoring) "Mon: ON" else "Mon: OFF") }

                    Button(
                        modifier = Modifier.weight(1f),
                        enabled = isRunning,
                        colors = ButtonDefaults.buttonColors(containerColor = if (isRecording) Color(0xFFEF4444) else Color(0xFF283148)),
                        onClick = {
                            if (!isRecording) {
                                val outFile = File(ctx.getExternalFilesDir(Environment.DIRECTORY_MUSIC), "vox_${System.currentTimeMillis()}.wav")
                                if (NativeAudioBridge.startRecording(outFile.absolutePath)) {
                                    lastWavPath = outFile.absolutePath
                                    isRecording = true
                                }
                            } else {
                                NativeAudioBridge.stopRecording()
                                isRecording = false
                            }
                        }
                    ) { Text(if (isRecording) "Stop Rec" else "Record") }
                }
            }
        }

        Spacer(Modifier.height(10.dp))

        TabRow(selectedTabIndex = activeTab, containerColor = Color(0xFF131722)) {
            listOf("I/O", "Tune", "Effects", "Beat/WAV").forEachIndexed { idx, title ->
                Tab(selected = activeTab == idx, onClick = { activeTab = idx }, text = { Text(title, fontSize = 12.sp) })
            }
        }

        Spacer(Modifier.height(10.dp))

        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            when (activeTab) {
                0 -> {
                    DeviceSelectorCard("Input Device", inputs, selectedIn) { id ->
                        selectedIn = id
                        if (isRunning) NativeAudioBridge.switchDevices(selectedIn, selectedOut)
                    }
                    DeviceSelectorCard("Output Device", outputs, selectedOut) { id ->
                        selectedOut = id
                        NativeAudioBridge.routeCommunicationIfNeeded(ctx, selectedOut)
                        if (isRunning) NativeAudioBridge.switchDevices(selectedIn, selectedOut)
                    }
                    MeterBar("Input Peak", inPeak)
                    MeterBar("Output Peak", outPeak)
                    ParamSlider("Input Gain", 0, 1.2f, 0f..4f)
                    ParamSlider("Noise Gate (dB)", 1, -52f, -85f..-15f)
                    ParamSlider("Monitor Volume", 3, 0.85f, 0f..1.5f)
                    ParamSlider("Master Boost", 4, 1.0f, 0.3f..2.5f)
                }
                1 -> {
                    ParamToggle("Auto-Tune Enable", 6, true)
                    ParamSlider("Key (0=C .. 11=B)", 10, 0f, 0f..11f, steps = 10)
                    ParamSlider("Scale (0=Maj,1=Min,2=Pent,3=Chr)", 11, 0f, 0f..3f, steps = 2)
                    ParamSlider("Correction Strength", 7, 0.95f, 0f..1f)
                    ParamSlider("Retune Speed", 8, 0.85f, 0.05f..1f)
                    ParamSlider("Auto-Tune Wet/Dry", 9, 1.0f, 0f..1f)
                    ParamToggle("Pitch & Formant Enable", 12, true)
                    ParamSlider("Manual Pitch (st)", 13, 0f, -12f..12f, steps = 23)
                    ParamSlider("Formant Shift (st)", 14, 0f, -10f..10f)
                }
                2 -> {
                    ParamToggle("EQ Enable", 15, true)
                    ParamSlider("EQ Low (dB)", 17, 0f, -12f..12f)
                    ParamSlider("EQ Mid (dB)", 18, 1.5f, -12f..12f)
                    ParamSlider("EQ High (dB)", 19, 3.0f, -12f..12f)
                    ParamToggle("Radio Bandpass", 20, false)

                    ParamToggle("Compressor Enable", 21, true)
                    ParamSlider("Comp Threshold (dB)", 22, -22f, -50f..0f)
                    ParamSlider("Comp Ratio", 23, 4f, 1f..14f)

                    ParamToggle("Vocal Enhancer", 25, true)
                    ParamSlider("Enhancer Air/Presence", 26, 0.45f, 0f..1f)
                    ParamSlider("Enhancer Wet/Dry", 27, 0.35f, 0f..1f)

                    ParamToggle("Distortion", 28, false)
                    ParamSlider("Dist Drive", 30, 25f, 0f..100f)
                    ParamSlider("Dist Wet/Dry", 31, 0.3f, 0f..1f)

                    ParamToggle("Chorus", 32, true)
                    ParamSlider("Chorus Wet/Dry", 35, 0.2f, 0f..1f)

                    ParamToggle("Stereo Doubler", 36, true)
                    ParamSlider("Doubler Width (ms)", 37, 22f, 8f..40f)
                    ParamSlider("Doubler Wet/Dry", 38, 0.25f, 0f..1f)

                    ParamToggle("Echo / Delay", 39, true)
                    ParamSlider("Delay Time (ms)", 40, 260f, 40f..700f)
                    ParamSlider("Delay Wet/Dry", 42, 0.18f, 0f..1f)

                    ParamToggle("Reverb", 43, true)
                    ParamSlider("Reverb Room Size", 44, 0.68f, 0.2f..0.95f)
                    ParamSlider("Reverb Wet/Dry", 46, 0.24f, 0f..1f)
                }
                3 -> {
                    Button(
                        modifier = Modifier.fillMaxWidth(),
                        enabled = isRunning,
                        onClick = {
                            beatOn = !beatOn
                            NativeAudioBridge.setParam(47, if (beatOn) 1f else 0f)
                        }
                    ) { Text(if (beatOn) "Stop Built-in Synth Beat" else "Play Built-in Synth Beat") }
                    ParamSlider("Beat Volume", 48, 0.65f, 0f..1.2f)
                    ParamSlider("Beat BPM", 49, 120f, 70f..160f)

                    lastWavPath?.let { path ->
                        Surface(shape = RoundedCornerShape(12.dp), color = Color(0xFF1A2030), modifier = Modifier.fillMaxWidth()) {
                            Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                Text("Saved WAV: ${File(path).name}", color = Color(0xFF10B981), fontWeight = FontWeight.Bold)
                                Button(onClick = {
                                    MediaPlayer().apply {
                                        setDataSource(path)
                                        setOnCompletionListener { it.release() }
                                        prepare()
                                        start()
                                    }
                                }) { Text("Play Recorded WAV") }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
fun DeviceSelectorCard(title: String, items: List<AudioEndpoint>, selectedId: Int, onSelect: (Int) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    val currentLabel = items.firstOrNull { it.id == selectedId }?.label ?: "System Default"
    Surface(shape = RoundedCornerShape(12.dp), color = Color(0xFF131722), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(12.dp)) {
            Text(title, fontSize = 12.sp, color = Color(0xFF94A3B8))
            Spacer(Modifier.height(4.dp))
            Box {
                OutlinedButton(onClick = { expanded = true }, modifier = Modifier.fillMaxWidth()) {
                    Text(currentLabel, maxLines = 1)
                }
                DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                    items.forEach { item ->
                        DropdownMenuItem(
                            text = { Text(item.label) },
                            onClick = { expanded = false; onSelect(item.id) }
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun MeterBar(label: String, peak: Float) {
    Column {
        Text("$label: ${String.format(Locale.US, "%.0f", peak * 100)}%", fontSize = 11.sp, color = Color(0xFF94A3B8))
        LinearProgressIndicator(
            progress = { peak.coerceIn(0f, 1f) },
            modifier = Modifier.fillMaxWidth().height(8.dp),
            color = if (peak > 0.85f) Color(0xFFEF4444) else Color(0xFF10B981)
        )
    }
}

@Composable
fun ParamSlider(label: String, paramId: Int, initial: Float, range: ClosedFloatingPointRange<Float>, steps: Int = 0) {
    var v by remember { mutableFloatStateOf(initial) }
    Column(Modifier.fillMaxWidth().background(Color(0xFF131722), RoundedCornerShape(10.dp)).padding(10.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text(label, fontSize = 12.sp, color = Color.White)
            Text(String.format(Locale.US, "%.2f", v), fontSize = 12.sp, color = Color(0xFF06B6D4))
        }
        Slider(value = v, valueRange = range, steps = steps, onValueChange = {
            v = it
            NativeAudioBridge.setParam(paramId, it)
        })
    }
}

@Composable
fun ParamToggle(label: String, paramId: Int, initial: Boolean) {
    var checked by remember { mutableStateOf(initial) }
    Row(
        Modifier.fillMaxWidth().background(Color(0xFF1A2030), RoundedCornerShape(10.dp)).padding(horizontal = 12.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(label, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, color = Color.White)
        Switch(checked = checked, onCheckedChange = {
            checked = it
            NativeAudioBridge.setParam(paramId, if (it) 1f else 0f)
        })
    }
}
