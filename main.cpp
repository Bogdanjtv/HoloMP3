#include <switch.h>
#include <SDL.h>
#include <mpg123.h>
#include <SDL_ttf.h>
#include <dirent.h>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>
#include <vector>
using std::string; using std::vector;

static const char *CFG = "sdmc:/switch/holomp3.txt";
struct Item { string name; bool dir; };
static SDL_Renderer *ren;
static TTF_Font *font, *small;
static string folder, playDir, title = "Nothing playing", note;
static vector<Item> items;
static vector<string> playlist;
static int sel, track = -1, vol = 90;
static float scroll, vel;
static bool running = true;
static int drag, startX, startY, lastY;   // drag: 1 list, 2 seek, 3 volume, 4 other
static bool moved;
static double seekTo;
static bool shuffle, repeat, paused;
static mpg123_handle *music;
static SDL_AudioDeviceID dev;
static long rate;
static bool finished;
static double pos, len;

static string join(const string &d, const string &n) { return d.back() == '/' ? d + n : d + "/" + n; }
static bool isMp3(const string &n) { return n.size() > 4 && !strcasecmp(n.c_str() + n.size() - 4, ".mp3"); }

// anything in /music/hidden is never listed or played
static bool isHidden(const string &p) {
    return !strncasecmp(p.c_str(), "sdmc:/music/hidden", 18) && (p.size() == 18 || p[18] == '/');
}

static bool scan(const string &path) {
    if (isHidden(path)) return false;
    DIR *d = opendir(path.c_str());
    if (!d) return false;
    folder = path; items.clear(); sel = 0; scroll = vel = 0;
    while (dirent *e = readdir(d)) {
        bool isDir = e->d_type == DT_DIR;
        if (e->d_name[0] != '.' && !isHidden(join(path, e->d_name)) && (isDir || isMp3(e->d_name))) items.push_back({e->d_name, isDir});
    }
    closedir(d);
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
        return a.dir != b.dir ? a.dir : strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
    return true;
}

static void audio(void *, Uint8 *out, int bytes) {
    static unsigned char buf[32768];
    size_t got = 0;
    SDL_memset(out, 0, bytes);
    if (finished) return;
    int r = mpg123_read(music, buf, std::min(bytes, (int)sizeof buf), &got);
    SDL_MixAudioFormat(out, buf, AUDIO_S16SYS, got, vol);
    if (r != MPG123_OK && r != MPG123_NEW_FORMAT) finished = true;
}

static void stop() {
    if (dev) SDL_CloseAudioDevice(dev);
    if (music) mpg123_delete(music);
    dev = 0; music = NULL; pos = len = 0; finished = false;
}

static bool load(const string &path) {
    music = mpg123_new(NULL, NULL);
    if (!music) return false;
    const long *rates; size_t n;
    mpg123_rates(&rates, &n);
    mpg123_format_none(music);
    for (size_t i = 0; i < n; i++) mpg123_format(music, rates[i], MPG123_MONO | MPG123_STEREO, MPG123_ENC_SIGNED_16);
    int ch, enc;
    if (mpg123_open(music, path.c_str()) != MPG123_OK || mpg123_getformat(music, &rate, &ch, &enc) != MPG123_OK) return false;
    mpg123_scan(music);   // exact length, so the bar and seeking work
    off_t total = mpg123_length(music);
    len = total > 0 ? double(total) / rate : 0;
    SDL_AudioSpec want = {};
    want.freq = rate; want.format = AUDIO_S16SYS; want.channels = ch; want.samples = 4096; want.callback = audio;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
    if (dev) SDL_PauseAudioDevice(dev, 0);
    return dev != 0;
}

static void play(int i) {
    if (playlist.empty()) return;
    track = (i + playlist.size()) % playlist.size();
    stop();
    title = playlist[track]; paused = false; note = "";
    if (!load(join(playDir, title))) { stop(); note = "Can't play this file"; }
}

static void next(int step) {
    if (shuffle && playlist.size() > 1) play(track + 1 + randomGet64() % (playlist.size() - 1));
    else play(track + step);
}

static void seek(double by) {
    if (!music) return;
    double to = std::max(0.0, pos + by);
    if (len > 0) to = std::min(to, std::max(0.0, len - 0.5));
    SDL_LockAudioDevice(dev);
    off_t at = mpg123_seek(music, off_t(to * rate), SEEK_SET);
    if (at >= 0) { pos = double(at) / rate; finished = false; }
    SDL_UnlockAudioDevice(dev);
}

static void open(int i) {
    if (i < 0 || i >= (int)items.size()) return;
    if (items[i].dir) { scan(join(folder, items[i].name)); return; }
    playlist.clear(); playDir = folder;
    int at = 0;
    for (int k = 0; k < (int)items.size(); k++) if (!items[k].dir) {
        if (k == i) at = playlist.size();
        playlist.push_back(items[k].name);
    }
    play(at);
}

static void up() {
    size_t s = folder.find_last_of('/');
    if (folder == "sdmc:/") return;
    scan(s <= 5 ? "sdmc:/" : folder.substr(0, s));
}

static void box(int x, int y, int w, int h, Uint32 c) {
    SDL_SetRenderDrawColor(ren, c >> 16, c >> 8, c, 255);
    SDL_Rect r = {x, y, w, h}; SDL_RenderFillRect(ren, &r);
}

static void text(const string &s, int x, int y, Uint32 c, TTF_Font *f, int maxW = 1200) {
    if (s.empty()) return;
    SDL_Color col = {Uint8(c >> 16), Uint8(c >> 8), Uint8(c), 255};
    SDL_Surface *su = TTF_RenderUTF8_Blended(f, s.c_str(), col);
    if (!su) return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, su);
    SDL_Rect src = {0, 0, std::min(su->w, maxW), su->h}, dst = {x, y, src.w, su->h};
    SDL_RenderCopy(ren, t, &src, &dst);
    SDL_DestroyTexture(t); SDL_FreeSurface(su);
}

static void disc(int cx, int cy, int r, Uint32 c, int alpha = 255) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, c >> 16, c >> 8, c, alpha);
    for (int dy = -r; dy <= r; dy++) {
        int dx = SDL_sqrt(r * r - dy * dy);
        SDL_RenderDrawLine(ren, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

// Holo switch: dark track with a slanted thumb
static void toggle(const char *label, int y, bool on) {
    text(label, 850, y + 6, 0xFFFFFF, font);
    box(1090, y, 150, 38, 0x2E2E2E);
    int x = on ? 1160 : 1090;
    SDL_SetRenderDrawColor(ren, on ? 0 : 0x66, on ? 0x99 : 0x66, on ? 0xCC : 0x66, 255);
    for (int r = 0; r < 38; r++) SDL_RenderDrawLine(ren, x + 12 - r * 12 / 38, y + r, x + 80 - r * 12 / 38, y + r);
    text(on ? "ON" : "OFF", x + (on ? 26 : 20), y + 7, 0xFFFFFF, small);
}

static void header(const string &s, int x, int y, int w) {
    text(s, x, y, 0x999999, small, w);
    box(x, y + 30, w, 2, 0x4A4A4A);
}

static void button(const string &label, int x, int y, int w, int h) {
    box(x, y, w, h, 0x333333);
    box(x, y + h - 3, w, 3, 0x33B5E5);
    int tw = 0, th = 0;
    TTF_SizeUTF8(small, label.c_str(), &tw, &th);
    text(label, x + (w - tw) / 2, y + (h - th) / 2, 0xFFFFFF, small);
}

static void statusBar() {
    box(0, 0, 1280, 32, 0x000000);
    time_t t = time(NULL); char b[8];
    strftime(b, sizeof b, "%H:%M", localtime(&t));
    text(b, 1200, 4, 0x33B5E5, small);
    u32 pct = 0; psmGetBatteryChargePercentage(&pct);
    box(1118, 9, 30, 15, 0x555555); box(1148, 13, 3, 7, 0x555555);
    box(1118, 9, 30 * pct / 100, 15, 0x33B5E5);
    text(std::to_string(pct) + "%", 1052, 4, 0x33B5E5, small);
}

static string clockStr(double s) {
    char b[16]; snprintf(b, sizeof b, "%d:%02d", int(s) / 60, int(s) % 60); return b;
}

static void saveFolder() {
    if (FILE *f = fopen(CFG, "w")) { fputs(folder.c_str(), f); fclose(f); note = "Start folder saved"; }
}
static void togglePause() {
    if (!music) { open(sel); return; }
    paused = !paused; SDL_PauseAudioDevice(dev, paused);
}
static float maxScroll() { return std::max(0, (int)items.size() * 64 - 512); }

static void slide(int x) {
    float f = std::min(1.0f, std::max(0.0f, (x - 850) / 390.0f));
    if (drag == 2) seekTo = f * len;
    if (drag == 3) vol = int(f * 128 + 0.5f);
}

static void touch(Uint32 type, int x, int y) {
    if (type == SDL_FINGERDOWN) {
        startX = x; startY = lastY = y; moved = fabsf(vel) > 2; vel = 0; drag = 4;
        if (x < 810 && y >= 128 && y < 640) drag = 1;
        else if (x > 820 && y >= 210 && y < 270 && len > 0) drag = 2;
        else if (x > 820 && y >= 555 && y < 625) drag = 3;
        slide(x);
    } else if (type == SDL_FINGERMOTION) {
        if (abs(x - startX) > 14 || abs(y - startY) > 14) moved = true;
        if (drag == 1 && moved) {
            vel = lastY - y;
            scroll = std::min(maxScroll(), std::max(0.0f, scroll + vel));
        }
        lastY = y;
        slide(x);
    } else if (type == SDL_FINGERUP) {
        int was = drag; drag = 0;
        if (was == 2) seek(seekTo - pos);
        if (moved || was == 2 || was == 3) return;
        vel = 0;
        if (was == 1) {
            int i = (y - 128 + int(scroll)) / 64;
            if (i >= 0 && i < (int)items.size()) { sel = i; open(i); }
        } else if (y >= 285 && y < 345 && x >= 850 && x < 1240) {
            int n = (x - 850) / 79;
            if (n == 0) next(-1); else if (n == 1) seek(-10); else if (n == 2) togglePause();
            else if (n == 3) seek(10); else next(1);
        } else if (x > 840 && y >= 398 && y < 444) shuffle = !shuffle;
        else if (x > 840 && y >= 452 && y < 498) repeat = !repeat;
        else if (y >= 32 && y < 82) {
            if (x >= 760 && x < 885) up();
            else if (x >= 892 && x < 1135) saveFolder();
            else if (x >= 1144) running = false;
        }
    }
}

static void draw() {
    box(0, 0, 1280, 720, 0x000000);
    statusBar();
    box(0, 32, 1280, 50, 0x222222);
    box(0, 80, 1280, 2, 0x33B5E5);
    text("\u266B", 32, 40, 0x33B5E5, font);
    text("HoloMP3", 72, 40, 0xFFFFFF, font);
    header(folder, 32, 90, 760);
    if (items.empty()) text("No folders or MP3s here", 32, 140, 0x888888, font);
    SDL_Rect clip = {32, 128, 760, 512};
    SDL_RenderSetClipRect(ren, &clip);
    for (int i = int(scroll) / 64; i < (int)items.size() && i * 64 - scroll < 512; i++) {
        int y = 128 + i * 64 - int(scroll);
        if (i == sel) box(32, y, 760, 62, 0x14536B);
        box(32, y + 63, 760, 1, 0x262626);
        text(items[i].dir ? "[ ]" : "\u266A", 48, y + 16, 0x33B5E5, font);
        text(items[i].name, 110, y + 16, 0xFFFFFF, font, 670);
    }
    SDL_RenderSetClipRect(ren, NULL);
    int full = items.size() * 64;
    if (full > 512) box(796, 128 + int(512 * scroll / full), 5, 512 * 512 / full, 0x33B5E5);
    header("NOW PLAYING", 850, 90, 390);
    text(title, 850, 140, 0xFFFFFF, font, 390);
    text(note.empty() ? (paused ? "Paused" : "") : note, 850, 185, 0x888888, small);
    box(850, 230, 390, 6, 0x444444);
    double shown = drag == 2 ? seekTo : pos;
    int at = len > 0 ? std::min(390, int(390 * shown / len)) : 0;
    box(850, 230, at, 6, 0x33B5E5);
    disc(850 + at, 233, 18, 0x33B5E5, 70);
    disc(850 + at, 233, 7, 0x33B5E5);
    text(clockStr(shown) + (len > 0 ? " / " + clockStr(len) : ""), 850, 248, 0xBBBBBB, small);
    const char *b[] = {"|<", "-10", paused || !music ? ">" : "||", "+10", ">|"};
    for (int i = 0; i < 5; i++) button(b[i], 850 + i * 79, 285, 74, 60);
    header("OPTIONS", 850, 360, 390);
    toggle("Shuffle", 402, shuffle);
    toggle("Repeat one", 456, repeat);
    text("Volume  " + std::to_string(vol * 100 / 128) + "%", 850, 520, 0xFFFFFF, font);
    int v = 390 * vol / 128;
    box(850, 585, 390, 6, 0x444444); box(850, 585, v, 6, 0x33B5E5);
    disc(850 + v, 588, 20, 0x33B5E5, 70); disc(850 + v, 588, 9, 0x33B5E5);
    button("Back", 760, 38, 120, 38);
    button("Set start folder", 892, 38, 240, 38);
    button("Exit", 1144, 38, 104, 38);
    SDL_RenderPresent(ren);
}

int main(int, char **) {
    plInitialize(PlServiceType_User);
    psmInitialize();
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    TTF_Init(); mpg123_init();
    ren = SDL_CreateRenderer(SDL_CreateWindow("Music", 0, 0, 1280, 720, 0), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    PlFontData fd;
    plGetSharedFontByType(&fd, PlSharedFontType_Standard);
    font = TTF_OpenFontRW(SDL_RWFromMem(fd.address, fd.size), 1, 26);
    small = TTF_OpenFontRW(SDL_RWFromMem(fd.address, fd.size), 1, 20);
    char saved[512] = "";
    if (FILE *f = fopen(CFG, "r")) { if (fgets(saved, sizeof saved, f)) saved[strcspn(saved, "\r\n")] = 0; fclose(f); }
    if (!(*saved && scan(saved)) && !scan("sdmc:/music")) scan("sdmc:/");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad; padInitializeDefault(&pad);
    appletSetMediaPlaybackState(true);
    while (running && appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) break;
        int n = items.size(), before = sel;
        if (n && (k & HidNpadButton_AnyDown)) sel = (sel + 1) % n;
        if (n && (k & HidNpadButton_AnyUp) && !(k & HidNpadButton_StickRUp)) sel = (sel + n - 1) % n;
        if (k & HidNpadButton_A) open(sel);
        if (k & HidNpadButton_B) up();
        if (k & HidNpadButton_X && music) togglePause();
        if (k & HidNpadButton_Y) saveFolder();
        if (k & HidNpadButton_L) next(-1);
        if (k & HidNpadButton_R) next(1);
        if (k & HidNpadButton_ZL) seek(-10);
        if (k & HidNpadButton_ZR) seek(10);
        if (k & HidNpadButton_StickRUp) vol = std::min(128, vol + 8);
        if (k & HidNpadButton_StickRDown) vol = std::max(0, vol - 8);
        if (k & HidNpadButton_Minus) shuffle = !shuffle;
        if (k & HidNpadButton_StickL) repeat = !repeat;
        if (sel != before && sel < (int)items.size()) {   // keep button selection in view
            if (sel * 64 < scroll) scroll = sel * 64;
            if (sel * 64 + 64 > scroll + 512) scroll = sel * 64 + 64 - 512;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_FINGERDOWN || e.type == SDL_FINGERMOTION || e.type == SDL_FINGERUP)
                    touch(e.type, e.tfinger.x * 1280, e.tfinger.y * 720);
        if (!drag) {   // glide after a swipe
            scroll = std::min(maxScroll(), std::max(0.0f, scroll + vel));
            vel *= 0.92f;
            if (fabsf(vel) < 0.5f) vel = 0;
        }
        if (music) {
            SDL_LockAudioDevice(dev);
            pos = double(mpg123_tell(music)) / rate;
            bool done = finished;
            SDL_UnlockAudioDevice(dev);
            if (done) repeat ? play(track) : next(1);
        }
        draw();
    }
    appletSetMediaPlaybackState(false);
    stop(); mpg123_exit(); TTF_Quit(); SDL_Quit(); psmExit(); plExit();
    return 0;
}
