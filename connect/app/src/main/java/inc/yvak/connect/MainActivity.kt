package inc.yvak.connect

import android.Manifest
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.text.format.Formatter
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.*
import androidx.compose.material.icons.outlined.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat

private val Red = Color(0xFFE04A32)
private val Green = Color(0xFF2F9A6B)
private val Light = lightColorScheme(
    primary = Red, onPrimary = Color.White, background = Color(0xFFFBF7EE), onBackground = Color(0xFF161B26), surface = Color(0xFFFBF7EE), onSurface = Color(0xFF161B26),
    surfaceVariant = Color(0xFFF3EBDA), onSurfaceVariant = Color(0xFF5B606B), outline = Color(0xFF161B26), surfaceContainer = Color(0xFFF3EBDA),
    surfaceContainerHigh = Color(0xFFF3EBDA), secondaryContainer = Color(0xFFF6D3C8), onSecondaryContainer = Color(0xFF161B26), error = Color(0xFFB3261E))
private val Dark = darkColorScheme(
    primary = Color(0xFFF0654C), onPrimary = Color.White, background = Color(0xFF1D2433), onBackground = Color(0xFFF3EBDA), surface = Color(0xFF1D2433), onSurface = Color(0xFFF3EBDA),
    surfaceVariant = Color(0xFF182030), onSurfaceVariant = Color(0xFFA9ADB8), outline = Color(0xFFE9DFC9), surfaceContainer = Color(0xFF182030),
    surfaceContainerHigh = Color(0xFF242D40), secondaryContainer = Color(0xFF4A2B2B), onSecondaryContainer = Color(0xFFF3EBDA))

class MainActivity : ComponentActivity() {
    private var asked by mutableStateOf<PairCode?>(null)          // ссылка привязки ждёт согласия
    private var files by mutableStateOf<List<Uri>>(emptyList())     // прислали через "Поделиться"
    private var words by mutableStateOf<String?>(null)
    private var wantScreen = false; private var wantSound = false

    private val project = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { r ->
        r.data?.takeIf { r.resultCode == RESULT_OK }?.let { LinkService.cast(this, it, wantScreen, wantSound) }
    }
    private val mic = registerForActivityResult(ActivityResultContracts.RequestPermission()) { if (it) askCast() else Hub.say("Без этого разрешения Android не отдаёт звук. Микрофон приложение не слушает.") }
    private val notes = registerForActivityResult(ActivityResultContracts.RequestPermission()) { }

    override fun onCreate(b: Bundle?) {
        super.onCreate(b)
        enableEdgeToEdge()
        Hub.start(this)
        if (b == null) take(intent)
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) notes.launch(Manifest.permission.POST_NOTIFICATIONS)
        setContent { MaterialTheme(if (isSystemInDarkTheme()) Dark else Light) { Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) { App() } } }
    }
    override fun onNewIntent(i: Intent) { super.onNewIntent(i); take(i) }
    override fun onStart() { super.onStart(); Hub.visible = true; if (Hub.phase == Phase.IDLE && asked == null) Hub.connect() }
    override fun onStop() { super.onStop(); Hub.visible = false; if (Hub.phase == Phase.SEARCH && !Player.on && !Cast.running) Hub.disconnect() }      // в фоне не ищем
    override fun onWindowFocusChanged(on: Boolean) { super.onWindowFocusChanged(on); if (on) Hub.offerClip() }

    private fun take(i: Intent?) {
        when (i?.action) {
            Intent.ACTION_VIEW -> asked = PairCode.parse(i.dataString)
            Intent.ACTION_SEND, Intent.ACTION_SEND_MULTIPLE -> {
                @Suppress("DEPRECATION")
                val u = if (i.action == Intent.ACTION_SEND) listOfNotNull(i.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)) else i.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM).orEmpty()
                val t = i.getStringExtra(Intent.EXTRA_TEXT)
                if (u.isNotEmpty()) files = u
                else if (t != null) words = t
            }
        }
    }
    fun cast(screen: Boolean, sound: Boolean) {
        wantScreen = screen; wantSound = sound
        if (sound && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) mic.launch(Manifest.permission.RECORD_AUDIO) else askCast()
    }
    private fun askCast() {
        val m = getSystemService(MediaProjectionManager::class.java)
        project.launch(if (Build.VERSION.SDK_INT >= 34) m.createScreenCaptureIntent(MediaProjectionConfig.createConfigForDefaultDisplay()) else m.createScreenCaptureIntent())
    }

    @Composable private fun App() {
        var scan by remember { mutableStateOf(false) }
        Box(Modifier.fillMaxSize()) {
            when {
                scan -> ScanPage { scan = false }
                Hub.phase == Phase.ONLINE -> Online()
                else -> Welcome { scan = true }
            }
        }
        LaunchedEffect(Hub.phase, files, words) {
            if (Hub.phase != Phase.ONLINE) return@LaunchedEffect
            if (files.isNotEmpty()) { Hub.upload(files); files = emptyList() }
            words?.let { Hub.sendClip(it); Hub.say("Текст в буфере обмена компьютера"); words = null }
        }
        asked?.let { c ->
            var err by remember(c) { mutableStateOf<String?>(null) }
            var busy by remember(c) { mutableStateOf(false) }
            AlertDialog(onDismissRequest = { asked = null }, title = { Text("Привязать компьютер?") },
                text = { Text(err ?: "Адрес ${c.host}. Соглашайтесь, только если код сейчас показывает ваш компьютер.") },
                confirmButton = { Button({ busy = true; Hub.pair(c) { e -> busy = false; if (e == null) asked = null else err = e } }, enabled = !busy) { Text(if (busy) "Связываюсь" else "Привязать") } },
                dismissButton = { TextButton({ asked = null }) { Text("Отмена") } })
        }
    }

    // ---- пока не подключены ----
    @Composable private fun Welcome(scan: () -> Unit) {
        var typing by remember { mutableStateOf(false) }
        var drop by remember { mutableStateOf<Pc?>(null) }
        Column(Modifier.fillMaxSize().safeDrawingPadding().verticalScroll(rememberScrollState()).padding(20.dp), verticalArrangement = Arrangement.spacedBy(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Image(painterResource(R.drawable.ic_yvak_mark), null, Modifier.size(44.dp))
                Spacer(Modifier.width(12.dp))
                Text("Ывак Connect", fontSize = 28.sp, fontWeight = FontWeight.Black)
            }
            if (Hub.pcs.isEmpty()) Card3 {
                Text("Телефон вместо пульта", fontSize = 20.sp, fontWeight = FontWeight.Bold)
                Spacer(Modifier.height(6.dp))
                Text("Мышь, клавиатура, экран компьютера, файлы и музыка в обе стороны. На компьютере с ЫвакОС откройте программу Ывак Connect и наведите камеру на код.")
            } else {
                Text(if (Hub.phase == Phase.SEARCH) "Ищу в вашей сети" else "Компьютеры", fontSize = 18.sp, fontWeight = FontWeight.Bold)
                if (Hub.phase == Phase.SEARCH) LinearProgressIndicator(Modifier.fillMaxWidth())
                Hub.pcs.forEach { pc ->
                    Card3(Modifier.combinedClickable(onLongClick = { drop = pc }) { Hub.disconnect(); Hub.connect(pc) }) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Outlined.DesktopWindows, null, Modifier.size(30.dp), tint = if (pc == Hub.current) MaterialTheme.colorScheme.primary else LocalContentColor.current)
                            Column(Modifier.weight(1f).padding(horizontal = 14.dp)) {
                                Text(pc.name, fontWeight = FontWeight.Bold)
                                Text(pc.host, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                            IconButton({ drop = pc }) { Icon(Icons.Outlined.LinkOff, "Забыть компьютер") }
                        }
                    }
                }
            }
            Hub.trouble?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Big("Навести на код", Icons.Outlined.QrCodeScanner, scan)
            OutlinedButton({ typing = true }, Modifier.fillMaxWidth().height(50.dp), shape = RoundedCornerShape(8.dp)) { Text("Вставить код из буфера") }
            Text("Телефон и компьютер должны быть в одной сети. Всё, что идёт между ними, зашифровано, через интернет ничего не проходит.", fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        if (typing) {
            var t by remember { mutableStateOf("") }
            AlertDialog(onDismissRequest = { typing = false }, title = { Text("Код привязки") },
                text = { OutlinedTextField(t, { t = it }, placeholder = { Text("yvak://connect?...") }, singleLine = true) },
                confirmButton = { Button({ asked = PairCode.parse(t); typing = false }, enabled = PairCode.parse(t) != null) { Text("Дальше") } },
                dismissButton = { TextButton({ typing = false }) { Text("Отмена") } })
        }
        drop?.let { pc ->
            AlertDialog(onDismissRequest = { drop = null }, title = { Text("Забыть компьютер?") }, text = { Text("${pc.name}. Чтобы подключиться снова, понадобится новый код.") },
                confirmButton = { Button({ Hub.forget(pc); drop = null }) { Text("Забыть") } }, dismissButton = { TextButton({ drop = null }) { Text("Отмена") } })
        }
    }

    @Composable private fun ScanPage(back: () -> Unit) {
        var ok by remember { mutableStateOf(checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) }
        var bad by remember { mutableStateOf(false) }
        val ask = androidx.activity.compose.rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok = it; if (!it) bad = true }
        LaunchedEffect(Unit) { if (!ok) ask.launch(Manifest.permission.CAMERA) }
        BackHandler(onBack = back)
        Box(Modifier.fillMaxSize().background(Color.Black)) {
            if (ok && !bad) AndroidView({ c -> Scanner(c, { bad = true }) { asked = it; back() } }, Modifier.fillMaxSize())
            Box(Modifier.align(Alignment.Center).size(250.dp).border(4.dp, Red, RoundedCornerShape(16.dp)))
            Column(Modifier.align(Alignment.BottomCenter).safeDrawingPadding().padding(24.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(14.dp)) {
                Text(if (bad) "Камера недоступна. Код можно вставить текстом." else "Код в окне Ывак Connect на компьютере", color = Color.White, textAlign = TextAlign.Center, fontWeight = FontWeight.Bold)
                Button(back) { Text("Назад") }
            }
        }
    }

    // ---- подключены ----
    @OptIn(ExperimentalMaterial3Api::class)
    @Composable private fun Online() {
        var tab by rememberSaveable { mutableIntStateOf(0) }
        BackHandler(tab != 0) { tab = 0 }
        if (tab == 1) { ScreenPage { tab = 0 }; return }
        if (tab == 5) { CameraPage { tab = 4 }; return }
        Scaffold(
            topBar = {
                TopAppBar(title = {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Box(Modifier.size(10.dp).clip(RoundedCornerShape(5.dp)).background(Green))
                        Text(Hub.current?.name ?: "", Modifier.padding(start = 10.dp), fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis, fontSize = 19.sp)
                        if (Hub.locked) Icon(Icons.Outlined.Lock, "Компьютер заблокирован", Modifier.padding(start = 8.dp).size(18.dp))
                    }
                }, actions = { IconButton({ Hub.disconnect() }) { Icon(Icons.Outlined.LinkOff, "Отключиться") } }, colors = TopAppBarDefaults.topAppBarColors(containerColor = MaterialTheme.colorScheme.background))
            },
            bottomBar = {
                NavigationBar {
                    listOf("Пульт" to Icons.Outlined.TouchApp, "Экран" to Icons.Outlined.DesktopWindows, "Программы" to Icons.Outlined.Apps, "Файлы" to Icons.Outlined.Folder, "Ещё" to Icons.Outlined.Tune).forEachIndexed { i, (n, ic) ->
                        NavigationBarItem(tab == i, { tab = i }, { Icon(ic, null) }, label = { Text(n, maxLines = 1, fontSize = 11.sp) })
                    }
                }
            }) { pad ->
            Column(Modifier.padding(pad).consumeWindowInsets(pad).imePadding().fillMaxSize()) {
              Now()
              Box(Modifier.weight(1f).fillMaxWidth()) {
                when (tab) { 0 -> Remote(); 2 -> Apps(); 3 -> Files(); else -> More { tab = 5 } }
                Hub.trouble?.let { t ->
                    Surface(Modifier.align(Alignment.BottomCenter).padding(16.dp).fillMaxWidth(), RoundedCornerShape(8.dp), MaterialTheme.colorScheme.onBackground, MaterialTheme.colorScheme.background) {
                        Row(verticalAlignment = Alignment.CenterVertically) { Text(t, Modifier.weight(1f).padding(14.dp)); TextButton({ Hub.trouble = null }) { Text("Ясно") } }
                    }
                }
              }
            }
        }
    }

    /** Что сейчас идёт между телефоном и компьютером. Нажатие на строку это прекращает. */
    @Composable private fun Now() {
        @Composable fun Line(icon: ImageVector, what: String, way: String, stop: () -> Unit) = Row(
            Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 3.dp).clip(RoundedCornerShape(8.dp)).background(MaterialTheme.colorScheme.primary).padding(start = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(icon, null, Modifier.size(20.dp), tint = Color.White)
            Column(Modifier.weight(1f).padding(horizontal = 10.dp, vertical = 6.dp)) {
                Text(what, color = Color.White, fontWeight = FontWeight.SemiBold, fontSize = 14.sp)
                Text(way, color = Color.White.copy(alpha = .85f), fontSize = 12.sp)
            }
            IconButton(stop) { Icon(Icons.Outlined.Close, "Прекратить", tint = Color.White) }
        }
        if (Player.on) Line(Icons.AutoMirrored.Outlined.VolumeUp, "Звук компьютера играет здесь", "компьютер → телефон") { Player.stop() }
        if (Cast.sound) Line(Icons.AutoMirrored.Outlined.VolumeUp, "Звук телефона играет на компьютере", "телефон → компьютер") { LinkService.castStop(this@MainActivity) }
        if (Cast.screen) Line(Icons.Outlined.Smartphone, "Компьютер видит экран телефона", "телефон → компьютер") { LinkService.castStop(this@MainActivity) }
    }

    @Composable private fun Closed(what: String) = Box(Modifier.fillMaxSize().padding(32.dp), Alignment.Center) { Text(what, textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant) }

    @Composable private fun KeyRow(mods: Mods, held: Set<Int>) {
        @Composable fun K(t: String, on: Boolean = false, f: () -> Unit) = Box(
            Modifier.defaultMinSize(46.dp, 42.dp).clip(RoundedCornerShape(6.dp)).background(if (on) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant)
                .border(1.5.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(6.dp)).clickable(onClick = f).padding(horizontal = 11.dp), Alignment.Center) { Text(t, fontWeight = FontWeight.SemiBold, fontSize = 14.sp, color = if (on) Color.White else MaterialTheme.colorScheme.onSurface) }
        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            K("Esc") { mods.press(Keys.ESC) }; K("Tab") { mods.press(Keys.TAB) }
            listOf("Ctrl" to Keys.CTRL, "Alt" to Keys.ALT, "Shift" to Keys.SHIFT, "Ы" to Keys.WIN).forEach { (n, k) -> K(n, k in held) { if (k == Keys.WIN && k in held) mods.press(Keys.WIN) else mods.toggle(k) } }
            K("←") { mods.press(Keys.LEFT) }; K("↑") { mods.press(Keys.UP) }; K("↓") { mods.press(Keys.DOWN) }; K("→") { mods.press(Keys.RIGHT) }
            K("Enter") { mods.press(Keys.ENTER) }; K("Del") { mods.press(Keys.DEL) }
            K("Home") { mods.press(Keys.HOME) }; K("End") { mods.press(Keys.END) }; K("PgUp") { mods.press(Keys.PGUP) }; K("PgDn") { mods.press(Keys.PGDN) }
            for (i in 1..12) K("F$i") { mods.press(Keys.f(i)) }
        }
    }

    @Composable private fun Remote() {
        if (!Hub.canInput) { Closed("На компьютере выключено управление с телефона: программа Ывак Connect, переключатель \"Мышь, клавиатура и запуск программ\"."); return }
        var held by remember { mutableStateOf(emptySet<Int>()) }
        val mods = remember { Mods { held = it } }
        var type by remember { mutableStateOf<TypeView?>(null) }
        Column(Modifier.fillMaxSize()) {
            Box(Modifier.weight(1f).fillMaxWidth().padding(horizontal = 12.dp).clip(RoundedCornerShape(12.dp)).background(MaterialTheme.colorScheme.surfaceVariant).border(2.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(12.dp))) {
                Text("Палец двигает указатель, тап щёлкает.\nДва пальца: прокрутка и правая кнопка.\nЗадержите палец, чтобы тащить.", Modifier.align(Alignment.Center), textAlign = TextAlign.Center, fontSize = 14.sp, color = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = .7f))
                AndroidView({ Pad(it) }, Modifier.fillMaxSize())
                AndroidView({ c -> TypeView(c, mods).also { type = it } }, Modifier.size(1.dp))
            }
            KeyRow(mods, held)
            Row(Modifier.padding(start = 12.dp, end = 12.dp, bottom = 10.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Big("Левая", null, { Hub.click(1) }, Modifier.weight(1f), plain = true)
                Big("Клавиатура", Icons.Outlined.Keyboard, { type?.show() }, Modifier.weight(1.5f))
                Big("Правая", null, { Hub.click(2) }, Modifier.weight(1f), plain = true)
            }
        }
    }

    @Composable private fun ScreenPage(back: () -> Unit) {
        val w = window
        DisposableEffect(Unit) {
            val bars = WindowCompat.getInsetsController(w, w.decorView)
            requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            bars.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            bars.hide(WindowInsetsCompat.Type.systemBars())
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            onDispose {
                requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
                bars.show(WindowInsetsCompat.Type.systemBars())
                w.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            }
        }
        var held by remember { mutableStateOf(emptySet<Int>()) }
        val mods = remember { Mods { held = it } }
        var view by remember { mutableStateOf<ScreenView?>(null) }
        var wait by remember { mutableStateOf("") }
        var type by remember { mutableStateOf<TypeView?>(null) }
        var touch by rememberSaveable { mutableStateOf(true) }
        var keys by rememberSaveable { mutableStateOf(false) }
        var open by rememberSaveable { mutableStateOf(true) }
        Box(Modifier.fillMaxSize().background(Color.Black).imePadding()) {
            if (!Hub.canScreen) Text("На компьютере выключен показ экрана", Modifier.align(Alignment.Center), color = Color.White)
            else {
                AndroidView({ c -> ScreenView(c) { wait = it }.also { view = it } }, Modifier.fillMaxSize(), update = { it.touch = touch })
                if (wait.isNotEmpty()) Text(wait, Modifier.align(Alignment.Center).padding(32.dp), color = Color.White, textAlign = TextAlign.Center)
            }
            AndroidView({ c -> TypeView(c, mods).also { type = it } }, Modifier.size(1.dp))
            if (keys) Box(Modifier.align(Alignment.BottomCenter).background(MaterialTheme.colorScheme.background)) { KeyRow(mods, held) }
            Row(Modifier.align(Alignment.TopEnd).padding(8.dp).clip(RoundedCornerShape(10.dp)).background(MaterialTheme.colorScheme.background.copy(alpha = .92f)).border(1.5.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(10.dp))) {
                if (open) {
                    IconButton(back) { Icon(Icons.AutoMirrored.Outlined.ArrowBack, "Назад") }
                    IconButton({ touch = !touch }) { Icon(if (touch) Icons.Outlined.TouchApp else Icons.Outlined.Mouse, if (touch) "Сейчас касания, сделать тачпадом" else "Сейчас тачпад, сделать касаниями") }
                    IconButton({ keys = true; type?.show() }) { Icon(Icons.Outlined.Keyboard, "Клавиатура") }
                    IconButton({ keys = !keys }) { Icon(Icons.Outlined.KeyboardCommandKey, "Клавиши") }
                    IconButton({ if (Player.on) Player.stop() else Player.start() }) { Icon(if (Player.on) Icons.AutoMirrored.Outlined.VolumeUp else Icons.AutoMirrored.Outlined.VolumeOff, "Звук компьютера") }
                }
                IconButton({ open = !open }) { Icon(if (open) Icons.Outlined.ChevronRight else Icons.Outlined.MoreHoriz, if (open) "Свернуть" else "Развернуть") }
            }
        }
    }

    @Composable private fun Apps() {
        var q by rememberSaveable { mutableStateOf("") }
        if (Hub.locked || !Hub.canInput) { Closed(if (Hub.locked) "Компьютер заблокирован. Разблокируйте его, пароль можно набрать с пульта." else "Запуск с телефона выключен на компьютере."); return }
        Column(Modifier.fillMaxSize().padding(horizontal = 14.dp)) {
            OutlinedTextField(q, { q = it }, Modifier.fillMaxWidth(), placeholder = { Text("Найти программу") }, leadingIcon = { Icon(Icons.Outlined.Search, null) }, singleLine = true, shape = RoundedCornerShape(10.dp))
            LazyVerticalGrid(GridCells.Adaptive(92.dp), Modifier.fillMaxSize(), contentPadding = PaddingValues(vertical = 14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                items(Hub.apps.filter { q.isBlank() || it.name.contains(q.trim(), true) || it.id.contains(q.trim(), true) }, key = { it.id }) { a ->
                    Column(Modifier.clip(RoundedCornerShape(10.dp)).clickable { Hub.launch(a.id) }.padding(6.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                        if (a.icon != null) Image(a.icon.asImageBitmap(), null, Modifier.size(52.dp)) else Icon(Icons.Outlined.Apps, null, Modifier.size(52.dp))
                        Text(a.name, Modifier.padding(top = 6.dp).height(34.dp), fontSize = 12.sp, lineHeight = 15.sp, maxLines = 2, textAlign = TextAlign.Center, overflow = TextOverflow.Ellipsis)
                    }
                }
            }
        }
    }

    @Composable private fun Files() {
        val c = LocalContext.current
        var path by rememberSaveable { mutableStateOf("") }
        var home by rememberSaveable { mutableStateOf("") }
        var list by remember { mutableStateOf<List<FileItem>>(emptyList()) }
        fun go(p: String) = Hub.list(p) { at, l -> path = at; if (home.isEmpty()) home = at; list = l }
        val pick = androidx.activity.compose.rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { if (it.isNotEmpty()) Hub.upload(it) }
        val open = !Hub.locked && Hub.canFiles
        LaunchedEffect(open) { if (open) go(path) }
        if (!open) { Closed(if (Hub.locked) "Файлы откроются, когда компьютер разблокируют." else "Доступ к файлам выключен на компьютере."); return }
        BackHandler(path != home && home.isNotEmpty()) { go(path.substringBeforeLast('/')) }
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(14.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            item { Big("Отправить на компьютер", Icons.Outlined.UploadFile, { pick.launch(arrayOf("*/*")) }) }
            items(Hub.transfers.take(5)) { t ->
                Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
                    Row { Icon(if (t.up) Icons.Outlined.ArrowUpward else Icons.Outlined.ArrowDownward, null, Modifier.size(18.dp)); Text(t.name, Modifier.padding(start = 8.dp).weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis, fontSize = 14.sp) }
                    if (t.state == null) LinearProgressIndicator({ if (t.size > 0) t.done.toFloat() / t.size else 0f }, Modifier.fillMaxWidth().padding(top = 4.dp)) else Text(t.state!!, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
            item {
                Row(Modifier.fillMaxWidth().padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (path != home) IconButton({ go(path.substringBeforeLast('/')) }) { Icon(Icons.AutoMirrored.Outlined.ArrowBack, "Выше") }
                    Text(if (path == home) "Домашняя папка" else path.substringAfterLast('/'), Modifier.weight(1f), fontWeight = FontWeight.Bold, fontSize = 18.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    IconButton({ go(path) }) { Icon(Icons.Outlined.Refresh, "Обновить") }
                }
            }
            items(list) { f ->
                Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).clickable { if (f.dir) go("$path/${f.name}") else Hub.download("$path/${f.name}") }.padding(10.dp), verticalAlignment = Alignment.CenterVertically) {
                    Icon(if (f.dir) Icons.Outlined.Folder else Icons.AutoMirrored.Outlined.InsertDriveFile, null, tint = if (f.dir) MaterialTheme.colorScheme.primary else LocalContentColor.current)
                    Text(f.name, Modifier.weight(1f).padding(horizontal = 12.dp), maxLines = 1, overflow = TextOverflow.Ellipsis)
                    if (!f.dir) { Text(Formatter.formatShortFileSize(c, f.size), fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant); Icon(Icons.Outlined.Download, "Скачать на телефон", Modifier.padding(start = 8.dp).size(20.dp)) }
                }
            }
        }
    }

    @Composable private fun CameraPage(back: () -> Unit) {
        val w = window
        val c = LocalContext.current
        DisposableEffect(Unit) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            onDispose { w.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); Watch.close() }
        }
        BackHandler(onBack = back)
        LaunchedEffect(Hub.canWatch) { if (Hub.canWatch) Watch.refresh() else Watch.close() }
        val cams = Watch.cams
        LaunchedEffect(cams) { if (Watch.camera == null) cams?.firstOrNull()?.let { Watch.show(it.index) } }
        Column(Modifier.fillMaxSize().safeDrawingPadding().verticalScroll(rememberScrollState()).padding(14.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(back) { Icon(Icons.AutoMirrored.Outlined.ArrowBack, "Назад") }
                Text("Камера и микрофон", Modifier.weight(1f), fontWeight = FontWeight.Bold, fontSize = 20.sp)
                if (Hub.canWatch) IconButton({ Watch.refresh() }) { Icon(Icons.Outlined.Refresh, "Обновить") }
            }
            if (!Hub.canWatch) {
                Card3 { Text("Доступ закрыт", fontWeight = FontWeight.Bold); Text("На компьютере откройте Ывак Connect и включите \"Камера и микрофон этого компьютера\". Пока телефон смотрит или слушает, на панели компьютера горит красный значок.") }
                return@Column
            }
            Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f).clip(RoundedCornerShape(10.dp)).background(Color.Black)) {
                AndroidView({ CameraView(it) }, Modifier.fillMaxSize(), update = { v -> Watch.tick; v.picture = Watch.frame; v.invalidate() })
                if (Watch.frame == null) Text(when { cams == null -> "Спрашиваю компьютер"; cams.isEmpty() -> "Камеры нет. Подключите её к компьютеру и нажмите \"Обновить\"."; Watch.camera == null -> "Камера выключена"; else -> "Включаю камеру" },
                    Modifier.align(Alignment.Center).padding(24.dp), color = Color.White, textAlign = TextAlign.Center)
                if (Watch.recording) {
                    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
                    LaunchedEffect(Unit) { while (true) { now = System.currentTimeMillis(); kotlinx.coroutines.delay(500) } }
                    val s = ((now - Watch.recordStart) / 1000).coerceAtLeast(0)
                    Text("Запись %d:%02d".format(s / 60, s % 60), Modifier.align(Alignment.TopStart).padding(8.dp).background(Red, RoundedCornerShape(6.dp)).padding(horizontal = 10.dp, vertical = 4.dp), color = Color.White, fontWeight = FontWeight.Bold)
                }
            }
            if (cams != null && cams.isNotEmpty()) Card3 {
                cams.forEach { cam -> Toggle(cam.name, if (cams.size > 1) "Камера ${cam.index + 1}" else "Камера", Watch.camera == cam.index) { if (it) Watch.show(cam.index) else Watch.hide() } }
            }
            Watch.micName?.let { m -> Card3 { Toggle("Слушать микрофон", m, Watch.listening) { Watch.listen(it) } } }
            if (Watch.camera != null || Watch.micName != null) {
                val what = if (Watch.camera != null) "Записать видео" else "Записать звук"
                Big(if (Watch.recording) "Остановить запись" else what, if (Watch.recording) Icons.Outlined.Stop else Icons.Outlined.FiberManualRecord, { if (Watch.recording) Watch.stopRecord() else Watch.startRecord(c) })
                if (Watch.frame != null) Big("Сделать снимок", Icons.Outlined.PhotoCamera, { Watch.photo(c) }, plain = true)
                Text("Записи остаются на телефоне, в папке ЫвакОС. На компьютере в это время горит красный значок.", fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Hub.trouble?.let { t -> Card3 { Text(t); TextButton({ Hub.trouble = null }) { Text("Ясно") } } }
        }
    }

    @Composable private fun More(camera: () -> Unit) {
        var ask by remember { mutableStateOf<Pair<String, Int>?>(null) }
        var clip by remember { mutableStateOf(Hub.store.flag("clip", true)) }
        var note by remember { mutableStateOf(Hub.store.flag("notes", false) && listening()) }
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(14.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Card3 {
                Text("Громкость компьютера: ${Hub.volume}", fontWeight = FontWeight.Bold)
                Slider(Hub.volume.toFloat(), { Hub.turnVolume(it.toInt()) }, valueRange = 0f..100f, enabled = Hub.canInput)
            }
            Card3 {
                Toggle("Звук компьютера в телефоне", "Музыка и фильмы с компьютера играют здесь", Player.on) { if (it) Player.start() else Player.stop() }
                Toggle("Звук телефона на компьютере", "Динамик телефона на это время замолчит", Cast.sound) { if (it) cast(Cast.screen, true) else LinkService.castStop(this@MainActivity) }
                Toggle("Экран телефона на компьютере", "Картинка откроется в отдельном окне", Cast.screen) { if (it) cast(true, Cast.sound) else LinkService.castStop(this@MainActivity) }
            }
            Big("Камера и микрофон", Icons.Outlined.Videocam, camera, plain = true)
            Card3 {
                Toggle("Общий буфер обмена", "Скопировали тут, вставили там", clip) { clip = it; Hub.store.setFlag("clip", it) }
                Toggle("Уведомления на компьютере", "Android попросит отдельное разрешение", note) {
                    Hub.store.setFlag("notes", it); note = it
                    if (it && !listening()) startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
                }
            }
            if (Hub.canInput) Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Big("Замок", Icons.Outlined.Lock, { Hub.power(1) }, Modifier.weight(1f), plain = true)
                Big("Рестарт", Icons.Outlined.RestartAlt, { ask = "Перезагрузить компьютер?" to 3 }, Modifier.weight(1f), plain = true)
                Big("Выкл", Icons.Outlined.PowerSettingsNew, { ask = "Выключить компьютер?" to 2 }, Modifier.weight(1f), plain = true)
            }
        }
        ask?.let { (t, n) ->
            AlertDialog(onDismissRequest = { ask = null }, title = { Text(t) }, text = { Text("Несохранённое в открытых программах пропадёт.") },
                confirmButton = { Button({ Hub.power(n); ask = null }) { Text("Да") } }, dismissButton = { TextButton({ ask = null }) { Text("Отмена") } })
        }
    }
    private fun listening() = Settings.Secure.getString(contentResolver, "enabled_notification_listeners").orEmpty().contains("$packageName/")

    // ---- мелочи ----
    @Composable private fun Toggle(t: String, sub: String, on: Boolean, f: (Boolean) -> Unit) = Row(Modifier.fillMaxWidth().clickable { f(!on) }.padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(end = 10.dp)) { Text(t, fontWeight = FontWeight.SemiBold); Text(sub, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant) }
        Switch(on, f)
    }
    private fun Modifier.block(line: Color, fill: Color, drop: Dp = 4.dp) = drawBehind {
        val r = CornerRadius(10.dp.toPx())
        drawRoundRect(line, Offset(drop.toPx(), drop.toPx()), size, r)
        drawRoundRect(line, size = size, cornerRadius = r)
        val b = 2.dp.toPx()
        drawRoundRect(fill, Offset(b, b), size.copy(size.width - 2 * b, size.height - 2 * b), CornerRadius(8.dp.toPx()))
    }
    @Composable private fun Card3(m: Modifier = Modifier, body: @Composable ColumnScope.() -> Unit) =
        Column(Modifier.fillMaxWidth().padding(end = 4.dp, bottom = 4.dp).block(MaterialTheme.colorScheme.outline, MaterialTheme.colorScheme.surfaceVariant).then(m).padding(16.dp), content = body)
    @Composable private fun Big(t: String, icon: ImageVector?, f: () -> Unit, m: Modifier = Modifier.fillMaxWidth(), plain: Boolean = false) {
        val fill = if (plain) MaterialTheme.colorScheme.surfaceVariant else MaterialTheme.colorScheme.primary
        val ink = if (plain) MaterialTheme.colorScheme.onSurface else Color.White
        Row(m.padding(end = 3.dp, bottom = 3.dp).block(MaterialTheme.colorScheme.outline, fill, 3.dp).clip(RoundedCornerShape(10.dp)).clickable(onClick = f).height(50.dp).padding(horizontal = 8.dp),
            Arrangement.Center, Alignment.CenterVertically) {
            if (icon != null) Icon(icon, null, Modifier.padding(end = 6.dp).size(20.dp), tint = ink)
            Text(t, color = ink, fontWeight = FontWeight.Bold, maxLines = 1, fontSize = 14.sp)
        }
    }
}
