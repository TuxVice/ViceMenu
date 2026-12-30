// ViceMenu: Main > Mods, every Lua mod and plugin with a page each (switch, version, time per frame, errors, settings,
// a newer version, remove), the data mods the installer put here, and installing a zip without leaving the game.
// Included by menu.cpp after pages/mods.cpp and built as part of it.
//
// What a zip may hold is checked first (model/modlist.h, the installer's rules), then it is taken apart into a folder
// beside ViceMenu.so: by ViceMenu's own zip reader (model/zipread.h), else bsdtar (libarchive) for a zip that reader
// can't read (ZIP64, another packing method). A package with game data isn't installed: on Windows install.bat has
// vicerpf rebuild the game's files for it, which ViceHook for Linux has no way to do.

void saveSettings(bool now);

std::vector<std::string> g_luaOff;      // ViceMenu.ini [mods] off: the Lua mods switched off (folder names)
std::vector<int> g_modListSlots;        // the per-mod pages' g_pages indexes, reused; cleared by build()
std::map<std::string, bool> g_modListFlags;  // the On switches, by "lua:<folder>" or "asi:<file>": nodes never move
bool g_keepModsPage;                    // a reload asked from Mods: come back to it

// Work done on a worker thread (an install, a version check), told and acted on by the script thread.
std::mutex g_modJobLock;
std::vector<std::string> g_modJobNotes;
bool g_modJobLua, g_modJobPlugins;
std::atomic<int> g_modJobs{0};

void modNote(const std::string& s, bool lua = false, bool plugins = false) {
    std::lock_guard<std::mutex> l(g_modJobLock);
    if (!s.empty()) g_modJobNotes.push_back(s);  // "" only asks for a reload: no empty notification
    g_modJobLua |= lua, g_modJobPlugins |= plugins;
}

std::string modsDir() {
    std::string d = besideMe("x");
    return d.substr(0, d.size() - 2);
}

// PATH (a file or a whole folder) to the desktop's trash, so a removal can be undone (UNDO false: gone for good); true
// when it is gone. A path the trash can't take (another file system) stays.
bool removeToTrash(const std::string& path, bool undo = true) {
    if (undo) vm::toTrash(path);
    else vm::removeTree(path);
    return !vm::existsAt(path);
}

// bsdtar (libarchive, which reads zips; GNU tar doesn't) with ARGS; its output into OUT. True when it exits 0. A plugin
// reload kills it (g_workers).
bool runTar(const std::vector<std::string>& args, std::string* out) {
    std::vector<std::string> argv{"bsdtar"};
    argv.insert(argv.end(), args.begin(), args.end());
    std::string ignored;
    return vm::run(argv, nullptr, out ? out : &ignored, 60000, g_workers.stopFlag()) == 0;
}

using vm::sha256Of;

std::string jsonText(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) out += c;
    }
    return out + "\"";
}

// Installs ZIP (a Lua mod zip, or a mod package without game data) into the plugins folder: its Lua part to
// scripts/<id>/ (the files the mod saved there kept, its store.json too), its plugins beside ViceMenu.so (a file they
// replace backed up in ViceHook-backup in ViceHook's folder), and a package's record in ViceHook-mods/<id>.json, as
// install.bat -Mod does on Windows, so an update knows what the last version put there. Says how it went with
// modNote. A worker thread (g_workers).
bool installZip(const std::string& zip) {
    std::string list, json, bytes, why;
    const std::string name = zip.substr(zip.find_last_of("//") + 1);
    if (FILE* f = fopen(zip.c_str(), "rb")) {
        char b[65536];
        for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) bytes.append(b, n);
        fclose(f);
    }
    std::vector<vm::ZipEntry> zipped;
    const bool ours = vm::zipEntries(bytes, &zipped, &why);
    std::vector<std::string> entries;
    for (vm::ZipEntry& e : zipped) entries.push_back(e.name = vm::entryName(e.name, e.utf8));
    if (!ours && !vm::zipStart(bytes)) return modNote(name + ": not installed (" + why + ")"), false;
    if (!ours && !runTar({"-tf", zip}, &list))
        return modNote(name + ": not installed (" + why + "; bsdtar could not read it either, or isn't installed)"), false;
    for (size_t at = 0; at < list.size();) {
        size_t nl = list.find('\n', at);
        std::string e = list.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? list.size() : nl + 1;
        if (!e.empty() && e.back() == '\r') e.pop_back();
        if (!e.empty()) entries.push_back(e);
    }
    if (std::find(entries.begin(), entries.end(), "vicemod.json") != entries.end()) {
        if (!ours) runTar({"-xOf", zip, "vicemod.json"}, &json);
        else for (const vm::ZipEntry& e : zipped)
            if (e.name == "vicemod.json" && !vm::zipRead(bytes, e, &json, &why)) return modNote(name + ": not installed (" + why + ")"), false;
    }
    const vm::ZipPlan plan = vm::planZip(entries, json);
    if (!plan.ok) return modNote(name + ": not installed (" + plan.why + ")"), false;
    if (plan.data) return modNote(name + ": it changes game data, which ViceMenu can't install on Linux"), false;
    const std::string dir = modsDir(), tmp = dir + "/ViceHook-install-tmp";
    const std::string rec = dir + "/ViceHook-mods/" + plan.id + ".json";
    bool isRec = false;
    vm::RecordedMod was;
    if (plan.package) was = vm::recordedMod(readFileText(rec, &isRec));
    if (was.data || was.other)  // what only install.bat can take out again
        return modNote(name + ": the version you have has files ViceMenu can't update: update it by hand, with the game closed"), false;
    vm::removeTree(tmp);
    if (mkdir(tmp.c_str(), 0755) != 0)
        return modNote(name + ": not installed (ViceHook-install-tmp in the mods folder is in use)"), false;
    bool ok = true;
    if (!ours) ok = runTar({"-xf", zip, "-C", tmp}, nullptr);
    for (const vm::ZipEntry& e : zipped) {  // planZip has checked every name
        if (!ok || e.name.empty() || e.name.back() == '/') continue;
        std::string data;
        if (!vm::zipRead(bytes, e, &data, &why)) {
            vm::removeTree(tmp);
            return modNote(name + ": not installed (" + why + ")"), false;
        }
        std::string out = tmp;
        for (size_t a = 0; a < e.name.size();) {  // each folder on the way, then the file
            const size_t b = e.name.find('/', a);
            const std::string part = e.name.substr(a, b == std::string::npos ? std::string::npos : b - a);
            out += "/" + part;
            if (b == std::string::npos) break;
            mkdir(out.c_str(), 0755);
            a = b + 1;
        }
        FILE* f = fopen(out.c_str(), "wb");
        ok = f && fwrite(data.data(), 1, data.size(), f) == data.size();
        if (f) ok = fclose(f) == 0 && ok;
    }
    if (ok && !vm::plainTree(tmp)) {  // before the first move
        vm::removeTree(tmp);
        return modNote(name + ": not installed (it has something that isn't a plain file or folder)"), false;
    }
    std::string record;
    if (ok && plan.scripts) {
        mkdir((dir + "/scripts").c_str(), 0755);
        const std::string& id = plan.id;
        ok = vm::moveTree(tmp + "/scripts/" + id, dir + "/scripts/" + id);
    }
    for (const std::string& a : plan.asi) {
        if (!ok) break;
        const std::string& w = a;
        const std::string to = dir + "/" + w;
        if (vl::exists(to)) {
            const std::string bak = dir.substr(0, dir.find_last_of("//")) + "/ViceHook-backup";
            mkdir(bak.c_str(), 0755);
            std::error_code e;
            std::filesystem::copy_file(to, bak + "/" + w + "." + std::to_string(vl::ticks()) + ".bak",
                                       std::filesystem::copy_options::overwrite_existing, e);
        }
        ok = vm::moveFile(tmp + "/asi/" + w, to);
        record += std::string(record.empty() ? "" : ",") + "{\"file\":" + jsonText(a) + ",\"sha256\":\"" + sha256Of(to) + "\"}";
    }
    vm::removeTree(tmp);
    if (!ok) return modNote(name + ": not all of it was installed (a file in use?)", plan.scripts, !plan.asi.empty()), false;
    bool lua = plan.scripts, plugins = !plan.asi.empty(), left = false;
    if (plan.package) {
        // What the last version had and this one doesn't goes, as install.ps1 does it. What can't go stays in the record.
        std::vector<std::pair<std::string, std::string>> gone;
        for (const auto& x : was.asi)
            if (std::none_of(plan.asi.begin(), plan.asi.end(), [&](const std::string& a) { return strcasecmp(a.c_str(), x.first.c_str()) == 0; }))
                gone.push_back(x);
        std::vector<std::string> keep =
            vm::othersPlugins(dir, plan.id, gone, [](const std::string& p) { bool read = false; return readFileText(p, &read); }, sha256Of);
        keep.insert(keep.end(), plan.asi.begin(), plan.asi.end());
        for (const auto& x : vm::removeOldPlugins(dir, was, keep, sha256Of, &plugins))
            record += std::string(record.empty() ? "" : ",") + "{\"file\":" + jsonText(x.first) + ",\"sha256\":" + jsonText(x.second) + "}", left = true;
        bool scripts = plan.scripts;
        const std::string& id = plan.id;
        const std::string had = dir + "/scripts/" + id;
        if (was.scripts && !scripts && vl::exists(had)) {
            const std::string bak = dir.substr(0, dir.find_last_of("//")) + "/ViceHook-backup";
            mkdir(bak.c_str(), 0755);
            lua = rename(had.c_str(), (bak + "/scripts-" + id + "-" + std::to_string(vl::ticks())).c_str()) == 0;
            if (!lua) scripts = left = true;
        }
        mkdir((dir + "/ViceHook-mods").c_str(), 0755);
        if (!vm::writeWhole(rec, "{\"id\":" + jsonText(plan.id) + ",\"name\":" + jsonText(plan.name) + ",\"version\":" + jsonText(plan.version) +
                                   ",\"asi\":[" + record + "],\"scripts\":" + (scripts ? "true" : "false") + ",\"data\":null}\n", 10))
            return modNote(plan.name + ": installed, but ViceHook-mods could not be written, so an update can't tell what it put there", lua, plugins), false;
    }
    modNote(plan.name + (plan.version.empty() ? "" : " " + plan.version) + " installed" +
                (left ? ", but files of the version before are in use: install it again after a restart" : ""), lua, plugins);
    return true;
}

// The latest release of REPO (owner/name on GitHub) against VERSION, told with modNote. Asked only when the player
// picks Check: one HTTPS request each, by the system's curl, as ViceHook's own update check. A worker thread.
void askVersion(const std::string& name, const std::string& repo, const std::string& version) {
    std::string body;
    if (!vm::onPath("curl")) return modNote(name + ": not checked (curl isn't installed)");
    vm::run({"curl", "--silent", "--fail", "--location", "--max-time", "5", "--max-filesize", "262144", "--user-agent", "ViceHook",
             "--header", "Accept: application/vnd.github+json", "https://api.github.com/repos/" + repo + "/releases/latest"},
            nullptr, &body, 8000, g_workers.stopFlag());
    if (g_workers.stopping()) return;
    const uint32_t latest = vm::versionIn(vm::jsonField(body, "tag_name")), mine = vm::versionIn(version);
    char v[16];
    snprintf(v, sizeof(v), "%u.%u.%u", latest >> 16, (latest >> 8) & 0xFF, latest & 0xFF);
    if (!latest) modNote(name + ": no answer from github.com/" + repo);
    else if (latest > mine) modNote(name + " " + v + " is out (this is " + version + "): github.com/" + repo + "/releases");
    else modNote(name + " " + version + " is the latest");
}

bool plainRepo(const std::string& r) {  // owner/name: what goes in the request's path
    const size_t slash = r.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= r.size() || r.find('/', slash + 1) != std::string::npos) return false;
    for (char c : r)
        if (!isalnum(static_cast<unsigned char>(c)) && !strchr("-_./", c)) return false;
    return r.find("..") == std::string::npos;
}

void checkVersion(const lh::Mod& m) {
    if (!plainRepo(m.repo)) return notifyf("%s names no GitHub repo to check (manifest.ini repo = owner/name)", m.name.c_str());
    g_modJobs++;
    if (!g_workers.start([name = m.name, repo = m.repo, version = m.version] {
            askVersion(name, repo, version);
            g_modJobs--;
        }))
        g_modJobs--;
}

// The script thread: what the worker threads found, and the reloads they ask for.
void tickModJobs() {
    std::vector<std::string> notes;
    bool lua, plugins;
    {
        std::lock_guard<std::mutex> l(g_modJobLock);
        notes.swap(g_modJobNotes);
        lua = g_modJobLua, plugins = g_modJobPlugins;
        g_modJobLua = g_modJobPlugins = false;
    }
    for (auto& n : notes) notifyText(n, "Mods: " + n);
    if (lua) g_luaReload = g_keepModsPage = true;
    static auto reload = menuProc<decltype(::pluginsReload)>("pluginsReload");
    if (plugins && reload) reload();
    if (!notes.empty()) g_dirtyPages = true;
}

// The plugins: those of the last load (getPluginInfo), then those switched off here (X.so.off beside ViceMenu).
struct AsiEntry { std::string file; int index; uint32_t error; bool off; };
std::vector<AsiEntry> asiList() {
    static auto count = menuProc<decltype(::getPluginCount)>("getPluginCount");
    static auto pinfo = menuProc<decltype(::getPluginInfo)>("getPluginInfo");
    std::vector<AsiEntry> out;
    for (int i = 0, n = count && pinfo ? count() : 0; i < n; i++) {
        char name[1024] = {};
        uint32_t err = 0;
        if (pinfo(i, name, sizeof(name), &err) >= 0) out.push_back({name, i, err, false});
    }
    for (const vl::Entry& e : vl::list(modsDir())) {
        if (e.dir || !vm::hasExtension(e.name, ".off")) continue;
        const std::string f = e.name.substr(0, e.name.size() - 4);
        if (vm::pluginFile(f) || vm::windowsPlugin(f)) out.push_back({f, -1, 0, true});
    }
    return out;
}

// Why the plugin at INDEX of the last load isn't running, a sentence for the player ("Needs X.so, ..."). Empty when it
// is, or under a ViceHook too old to say.
std::string pluginWhy(int index) {
    static auto needs = menuProc<decltype(::getPluginNeeds)>("getPluginNeeds");
    char b[1024] = "";
    if (needs && index >= 0) needs(index, b, sizeof(b));
    b[0] = static_cast<char>(toupper(static_cast<unsigned char>(b[0])));
    return b;
}

// The zips the player can install: in Downloads and beside ViceMenu.so, newest first, at most 15.
std::vector<std::string> zipsToInstall() {
    std::vector<std::pair<uint64_t, std::string>> found;
    std::vector<std::string> dirs{modsDir()};
    if (const std::string dl = vm::downloadsFolder(); !dl.empty()) dirs.push_back(dl);
    for (auto& d : dirs)
        for (const vl::Entry& e : vl::list(d))
            if (!e.dir && vm::hasExtension(e.name, ".zip")) found.push_back({static_cast<uint64_t>(e.mtime), d + "/" + e.name});
    std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<std::string> out;
    for (auto& f : found)
        if (out.size() < 15) out.push_back(f.second);
    return out;
}

// Switches the Lua mod FOLDER on or off (kept in ViceMenu.ini) and reloads the Lua mods.
void switchLuaMod(const std::string& folder, bool on) {
    g_luaOff.erase(std::remove(g_luaOff.begin(), g_luaOff.end(), folder), g_luaOff.end());
    if (!on) g_luaOff.push_back(folder);
    static auto back = menuProc<decltype(::turnPluginOn)>("turnPluginOn");  // set aside by the culprit search (B67)
    if (on && back) back(("scripts/" + folder).c_str());
    g_lua.setOff(g_luaOff);
    g_luaReload = g_keepModsPage = true;
    saveSettings(true);
}

int modListSlot(size_t i) {
    while (g_modListSlots.size() <= i) g_modListSlots.push_back(addPage(Page{}));
    return g_modListSlots[i];
}

// Why a mod is off for this start only, in the menu's language (WHY is src/modguard.cpp's)
const char* heldText(const char* why) {
    return strstr(why, "safe mode") ? tr("Safe mode is on") : tr("The culprit search has it off for this start");
}

void buildModList() {
    static auto asideOf = menuProc<decltype(::getModAside)>("getModAside");
    static auto ptime = menuProc<decltype(::getPluginTime)>("getPluginTime");
    static auto reload = menuProc<decltype(::pluginsReload)>("pluginsReload");
    Page& top = g_pages[MODLIST_P];
    top = {tr("Mods"), {}};
    top.items.push_back(link("Install from a zip", MODZIP_P));
    top.items.push_back(action("Check for newer versions", [] {
        int asked = 0;
        for (auto& m : g_lua.mods())
            if (plainRepo(m->repo)) checkVersion(*m), asked++;
        if (!asked) notify("No mod here names a GitHub repo (manifest.ini repo = owner/name)");
    }));
    if (savesThere()) top.items.push_back(link("Save backups", SAVES_P));
    size_t slot = 0;
    top.items.push_back(info("Lua mods"));
    auto& mods = g_lua.mods();
    for (size_t mi = 0; mi < mods.size(); mi++) {
        const lh::Mod& m = *mods[mi];
        const std::string folder = m.folder, label = m.version.empty() ? m.name : m.name + " " + m.version;
        char state[64];
        char heldWhy[256] = "";
        const bool held = m.aside && asideOf && asideOf(("scripts/" + folder).c_str(), heldWhy, sizeof(heldWhy)) == 2;
        if (m.on) snprintf(state, sizeof(state), "%.2f ms", m.avgMs);
        else if (held) snprintf(state, sizeof(state), "%s", tr("off for this start"));
        else snprintf(state, sizeof(state), "%s", tr(m.aside ? "set aside" : m.switchedOff ? "off" : "error"));
        Page p{label, {}};
        bool& flag = g_modListFlags["lua:" + folder];
        flag = m.on || !m.switchedOff;
        if (!held) p.items.push_back(toggle("On", &flag, [folder](bool v) { switchLuaMod(folder, v); }));
        if (m.on && !m.pages.empty() && m.pages[0].menu >= 0) p.items.push_back(link("Open its page", m.pages[0].menu));
        for (auto& pg : m.pages)
            if (pg.settings && pg.menu >= 0) p.items.push_back(link("Its settings", pg.menu));
        if (!m.version.empty()) p.items.push_back(info(trf("Version %s", m.version.c_str())));
        if (m.on) p.items.push_back(info(trf("Time per frame: %.2f ms, at most %.2f ms", m.avgMs, m.maxMs)));
        if (held) p.items.push_back(info(heldText(heldWhy)));
        else if (m.aside) addWrapped(p, trf("Set aside by ViceHook: %s", m.error.c_str()));
        else if (!m.on && !m.switchedOff) {
            std::string why = m.error.substr(0, m.error.find('\n'));
            addWrapped(p, why);
            if (!m.otherHook)
                addWrapped(p, m.needsUpdate ? tr("Update ViceHook for Linux and ViceMenu")
                                            : tr("Look for a newer version of this mod, or tell its author"));
        }
        if (!m.repo.empty()) {
            const size_t at = mi;
            p.items.push_back(action("Check for a newer version", [at] {
                if (at < g_lua.mods().size()) checkVersion(*g_lua.mods()[at]);
            }));
        }
        if (m.builtin() && !vl::exists(m.dir))
            p.items.push_back(info("Built into ViceMenu: it can be switched off, not removed"));
        else if (m.builtin())
            p.items.push_back(info("Built into ViceMenu: scripts/time holds what it saved"));
        else
            p.items.push_back(action("Remove (to the trash)", [folder] {
                if (!removeToTrash(besideMe(("scripts/" + folder).c_str())))
                    return notifyf("%s: not removed (the trash couldn't take it)", folder.c_str());
                notifyf("%s removed (it is in the trash)", folder.c_str());
                g_luaReload = g_keepModsPage = true;
            }));
        for (auto& it : p.items) it.id.clear();
        const int at = modListSlot(slot++);
        g_pages[at] = std::move(p);
        Item l;
        l.label = label + ": " + state;
        l.page = at;
        top.items.push_back(std::move(l));
    }
    top.items.push_back(info("Plugins (.so)"));
    for (const AsiEntry& a : asiList()) {
        Page p{a.file, {}};
        const bool self = strcasecmp(a.file.c_str(), "ViceMenu.so") == 0;
        // One ViceHook loaded from VISE's plugins folder: its file isn't beside ViceMenu, so nothing here can move it
        const bool here = a.off || vl::exists(besideMe(a.file.c_str()));
        float most = 0, avg = a.index >= 0 && ptime && !a.error ? ptime(a.index, &most) : -1;
        char state[64];
        if (a.off) snprintf(state, sizeof(state), "%s", tr("off"));
        else if (a.error == VH_PLUGIN_SWITCHED_OFF) snprintf(state, sizeof(state), "%s", tr("switched off by ViceHook"));
        else if (a.error == VH_PLUGIN_SET_ASIDE) snprintf(state, sizeof(state), "%s", tr("set aside"));
        else if (a.error == VH_PLUGIN_HELD) snprintf(state, sizeof(state), "%s", tr("off for this start"));
        else if (a.error) snprintf(state, sizeof(state), "%s", tr("refused"));
        else if (avg >= 0) snprintf(state, sizeof(state), "%.2f ms", avg);
        else snprintf(state, sizeof(state), "%s", tr("on"));
        if (self) {
            p.items.push_back(info("ViceMenu itself: remove ViceMenu.so to stop it"));
        } else if (!here) {
            p.items.push_back(info("Not in the folder of ViceMenu.so, so it can't be changed here"));
        } else if (reload && a.error != VH_PLUGIN_HELD) {
            bool& flag = g_modListFlags["asi:" + a.file];
            flag = !a.off && a.error != VH_PLUGIN_SET_ASIDE;
            const std::string file = a.file;
            p.items.push_back(toggle("On", &flag, [file](bool v) {
                static auto turnOn = menuProc<decltype(::turnPluginOn)>("turnPluginOn");
                const std::string w = besideMe(file.c_str()), off = w + ".off";
                const int back = v && turnOn ? turnOn(file.c_str()) : 0;
                if (back && vl::exists(w)) {
                    if (back == 2) notifyf("%s on for this run only: ViceHook-setaside.txt can't be written", file.c_str());
                    else notifyf("%s on: plugins reload", file.c_str());
                    return modNote("", false, true);
                }
                if (vl::exists(v ? w : off) || rename(v ? off.c_str() : w.c_str(), v ? w.c_str() : off.c_str()) != 0)
                    return notifyf("%s: not switched (a file in use?)", file.c_str());
                notifyf(v ? "%s on: plugins reload" : "%s off: plugins reload", file.c_str());
                modNote("", false, true);  // the reload, from the next frame
            }));
        }
        if (a.error == VH_PLUGIN_SWITCHED_OFF) p.items.push_back(info("ViceHook switched it off after its code faulted three times"));
        else if (a.error == VH_PLUGIN_SET_ASIDE || a.error == VH_PLUGIN_HELD) {
            static auto needs = menuProc<decltype(::getPluginNeeds)>("getPluginNeeds");
            char why[400] = "";
            if (needs) needs(a.index, why, sizeof(why));
            if (a.error == VH_PLUGIN_HELD) p.items.push_back(info(heldText(why)));
            else addWrapped(p, trf("Set aside by ViceHook: %s", why));
        } else if (const std::string why = a.error ? pluginWhy(a.index) : ""; !why.empty()) addWrapped(p, why);
        else if (a.error) p.items.push_back(info(trf("Not loaded: error %u (ViceHook.log)", a.error)));
        else if (avg >= 0) p.items.push_back(info(trf("Time per frame: %.2f ms, at most %.2f ms", avg, most)));
        if (!self && here && reload) {
            const std::string file = a.file + (a.off ? ".off" : "");
            const bool loaded = !a.off && !a.error;
            p.items.push_back(action("Remove (to the trash)", [file, loaded] {
                if (!removeToTrash(besideMe(file.c_str())))
                    return notifyf("%s: not removed (the trash couldn't take it)", file.c_str());
                notifyf("%s removed (it is in the trash)", file.c_str());
                if (loaded) modNote("", false, true);
            }));
        }
        for (auto& it : p.items) it.id.clear();
        const int at = modListSlot(slot++);
        g_pages[at] = std::move(p);
        Item l;
        l.label = a.file + ": " + state;
        l.page = at;
        top.items.push_back(std::move(l));
    }
    // Data mods: the installer's records with game data. vicerpf rebuilt the game's files for them, so they change
    // only with the game closed.
    bool dataTitle = false;
    for (const vl::Entry& e : vl::list(besideMe("ViceHook-mods"))) {
        if (e.dir || !vm::hasExtension(e.name, ".json")) continue;
        bool ok = false;
        const std::string rec = readFileText(besideMe(("ViceHook-mods/" + e.name).c_str()), &ok);
        if (!ok || rec.find("\"data\":null") != std::string::npos || rec.find("\"data\": null") != std::string::npos ||
            rec.find("\"data\"") == std::string::npos)
            continue;
        if (!dataTitle) top.items.push_back(info("Data mods (they change with the game closed)")), dataTitle = true;
        const std::string id = vm::jsonField(rec, "id");
        top.items.push_back(info(trf("%s %s: installed with install.bat (%s)", vm::jsonField(rec, "name").c_str(),
                                     vm::jsonField(rec, "version").c_str(), id.c_str())));
    }
    for (auto& it : top.items)
        if (it.page >= 0 && it.page != MODZIP_P && it.page != SAVES_P) it.id.clear();

    Page& zips = g_pages[MODZIP_P];
    zips = {tr("Install from a zip"), {}};
    for (const std::string& z : zipsToInstall()) {
        const std::string name = z.substr(z.find_last_of("//") + 1);
        zips.items.push_back(named(action(trf("Install %s", name.c_str()), [z] {
            if (g_modJobs > 0) return notify("An install or a check is still running");
            g_modJobs++;
            notify("Installing...");
            if (!g_workers.start([z] {
                    installZip(z);
                    g_modJobs--;
                }))
                g_modJobs--;
        }), ""));
    }
    if (zips.items.empty()) zips.items.push_back(info("No .zip in Downloads or beside ViceMenu.so"));
    zips.items.push_back(info("A Lua mod zip, or a package without game data"));
}
