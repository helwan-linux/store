/*
 * logic.c - pure helpers (no GTK, no libalpm). See logic.h.
 */
#include "logic.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* =========================================================
 * Categories
 * ========================================================= */

static const char *const category_labels[LOGIC_CATEGORY_COUNT] = {
    "Multimedia", "Games", "Development", "System Tools",
    "Internet", "Office", "Graphics"
};

const char *logic_category_label(int index)
{
    if (index < 0 || index >= LOGIC_CATEGORY_COUNT)
        return "";
    return category_labels[index];
}

guint logic_category_bit(int index)
{
    if (index < 0 || index >= LOGIC_CATEGORY_COUNT)
        return 0;
    return 1u << index;
}

typedef struct {
    guint bit;
    const char *const *names;     /* exact package names (curated)      */
    const char *const *prefixes;  /* package name prefixes (curated)    */
    const char *const *words;     /* whole words in name / description  */
} CategoryRule;

static const char *const mm_names[] = {
    "vlc", "mpv", "ffmpeg", "audacity", "obs-studio", "handbrake",
    "kdenlive", "shotcut", "openshot", "rhythmbox", "clementine",
    "strawberry", "elisa", "totem", "celluloid", "smplayer", "mplayer",
    "spotify", "lollypop", "amarok", "cmus", "deadbeef", "pavucontrol",
    "easyeffects", "mixxx", "ardour", "lmms", "musescore", "yt-dlp",
    "kodi", "mkvtoolnix-gui", "sox", "flac", "lame", "pipewire",
    "pulseaudio", "gstreamer", NULL
};
static const char *const mm_prefixes[] = { "gst-", "vlc-", NULL };
static const char *const mm_words[] = {
    "audio", "video", "videos", "music", "multimedia", "media", "player",
    "codec", "codecs", "podcast", "podcasts", "mp3", "flac", "midi", "dvd",
    "subtitle", "subtitles", "transcoder", "synthesizer", "daw",
    "gstreamer", "ffmpeg", NULL
};

static const char *const game_names[] = {
    "steam", "lutris", "wine", "wine-staging", "wine-mono", "wine-gecko",
    "winetricks", "protontricks", "heroic-games-launcher-bin", "retroarch",
    "dolphin-emu", "pcsx2", "ppsspp", "duckstation", "mgba", "mednafen",
    "dosbox", "dosbox-staging", "scummvm", "openttd", "minetest", "luanti",
    "supertuxkart", "supertux", "0ad", "xonotic", "openra", "wesnoth",
    "freeciv", "gnome-chess", "gnuchess", "aisleriot", "gnome-mines",
    "gnome-sudoku", "kmines", "ksudoku", "prismlauncher", "gamemode",
    "mangohud", "goverlay", "antimicrox", NULL
};
static const char *const game_prefixes[] = { "steam-", "retroarch-", NULL };
static const char *const game_words[] = {
    "game", "games", "gaming", "arcade", "puzzle", "roguelike", "shooter",
    "platformer", "gamepad", NULL
};

static const char *const dev_names[] = {
    "gcc", "clang", "llvm", "cmake", "meson", "ninja", "make", "automake",
    "autoconf", "pkgconf", "git", "git-lfs", "github-cli", "gitg",
    "lazygit", "tig", "python", "python-pip", "python-pipx",
    "python-virtualenv", "python-poetry", "nodejs", "npm", "yarn", "pnpm",
    "deno", "bun", "rust", "rustup", "cargo", "go", "maven", "gradle",
    "kotlin", "scala", "php", "ruby", "perl", "lua", "luajit", "gdb",
    "lldb", "valgrind", "strace", "ltrace", "perf", "ccache", "shellcheck",
    "docker", "docker-compose", "podman", "buildah", "vim", "neovim",
    "emacs", "code", "kate", "qtcreator", "kdevelop", "gnome-builder",
    "geany", "vscodium", "visual-studio-code-bin", "jupyter-notebook",
    "postman-bin", "insomnia", "sqlitebrowser", "dbeaver", "android-tools",
    "base-devel", "cppcheck", "bear", "doxygen", "nasm", "yasm", "gettext",
    NULL
};
static const char *const dev_prefixes[] = { "jdk", "dotnet-", NULL };
static const char *const dev_words[] = {
    "compiler", "compilers", "debugger", "ide", "sdk", "toolchain",
    "interpreter", "programming", "developer", "developers", "debugging",
    "profiler", "linter", "bytecode", "vcs", "javascript", "typescript",
    "development", NULL
};

static const char *const sys_names[] = {
    "networkmanager", "network-manager-applet", "nm-connection-editor",
    "wpa_supplicant", "iwd", "bluez", "bluez-utils", "blueman", "cups",
    "system-config-printer", "systemd", "grub", "efibootmgr", "os-prober",
    "gparted", "htop", "btop", "bpytop", "glances", "nvtop", "bleachbit",
    "timeshift", "ufw", "gufw", "firewalld", "nftables", "fwupd", "tlp",
    "power-profiles-daemon", "thermald", "reflector", "pacman-contrib",
    "flatpak", "openssh", "rsync", "smartmontools", "hdparm", "lvm2",
    "mdadm", "cryptsetup", "ntfs-3g", "exfatprogs", "dosfstools",
    "btrfs-progs", "e2fsprogs", "xfsprogs", "udisks2", "gvfs", "polkit",
    "sudo", "tmux", "alacritty", "kitty", "konsole", "gnome-terminal",
    "xterm", "terminator", "tilix", "foot", "wezterm", "neofetch",
    "fastfetch", "inxi", "lshw", "hwinfo", "dmidecode", "usbutils",
    "pciutils", "lsof", "iotop", "ncdu", "baobab", "cronie", "logrotate",
    "zram-generator", "earlyoom", "intel-ucode", "amd-ucode", "linux",
    "linux-lts", "linux-zen", "linux-hardened", "linux-firmware", "mkinitcpio",
    NULL
};
static const char *const sys_prefixes[] = {
    "linux-", "networkmanager-", "xf86-", "nvidia", NULL
};
static const char *const sys_words[] = {
    "kernel", "firmware", "bootloader", "firewall", "filesystem",
    "filesystems", "partition", "partitions", "daemon", "monitor",
    "monitoring", "backup", "driver", "drivers", "systemd", "terminal",
    "network", "networking", "wifi", "bluetooth", "printer", "printers",
    "printing", "disk", "usb", NULL
};

static const char *const net_names[] = {
    "firefox", "firefox-developer-edition", "librewolf", "chromium",
    "google-chrome", "brave-bin", "vivaldi", "opera", "falkon", "epiphany",
    "qutebrowser", "thunderbird", "evolution", "geary", "kmail",
    "claws-mail", "telegram-desktop", "discord", "signal-desktop",
    "element-desktop", "whatsapp-for-linux", "zoom", "slack-desktop",
    "transmission-gtk", "transmission-qt", "qbittorrent", "deluge-gtk",
    "filezilla", "wget", "curl", "aria2", "yt-dlp", "nextcloud-client",
    "dropbox", "syncthing", "remmina", "openvpn", "wireguard-tools",
    "tor", "torbrowser-launcher", "hexchat", "weechat", "irssi", "pidgin",
    "fractal", "nheko", "kdeconnect", NULL
};
static const char *const net_words[] = {
    "browser", "browsers", "email", "chat", "messenger", "messaging",
    "torrent", "bittorrent", "irc", "ftp", "vpn", "downloader", "rss",
    "xmpp", "webmail", NULL
};

static const char *const office_names[] = {
    "onlyoffice-bin", "wps-office", "okular", "evince", "zathura",
    "zathura-pdf-mupdf", "xournalpp", "masterpdf-editor", "pdfarranger",
    "calibre", "foliate", "gnumeric", "abiword", "scribus", "obsidian",
    "joplin-desktop", "zotero", "gnucash", "homebank", "kmymoney",
    "gnome-calendar", "gnome-contacts", "cherrytree", "typora",
    "ghostwriter", "marktext", "lyx", "texstudio", "texmaker", "poppler",
    NULL
};
static const char *const office_prefixes[] = {
    "libreoffice", "texlive", "calligra", "onlyoffice", NULL
};
static const char *const office_words[] = {
    "office", "spreadsheet", "spreadsheets", "pdf", "document", "documents",
    "ebook", "ebooks", "epub", "notes", "presentation", "presentations",
    "calendar", "latex", "accounting", NULL
};

static const char *const gfx_names[] = {
    "gimp", "inkscape", "krita", "blender", "darktable", "rawtherapee",
    "imagemagick", "graphicsmagick", "shotwell", "gwenview", "eog", "feh",
    "ristretto", "digikam", "kolourpaint", "mypaint", "pinta", "drawing",
    "gthumb", "nomacs", "sxiv", "flameshot", "spectacle", "shutter",
    "openscad", "freecad", "librecad", "sweethome3d", "aseprite",
    "synfig-studio", "pencil2d", "luminance-hdr", "hugin", "imv", NULL
};
static const char *const gfx_prefixes[] = { "gimp-", NULL };
static const char *const gfx_words[] = {
    "image", "images", "photo", "photos", "raster", "vector", "painting",
    "screenshot", "screenshots", "retouching", "illustration", "3d", NULL
};

static const CategoryRule rules[LOGIC_CATEGORY_COUNT] = {
    { CAT_MULTIMEDIA,  mm_names,     mm_prefixes,     mm_words     },
    { CAT_GAMES,       game_names,   game_prefixes,   game_words   },
    { CAT_DEVELOPMENT, dev_names,    dev_prefixes,    dev_words    },
    { CAT_SYSTEM,      sys_names,    sys_prefixes,    sys_words    },
    { CAT_INTERNET,    net_names,    NULL,            net_words    },
    { CAT_OFFICE,      office_names, office_prefixes, office_words },
    { CAT_GRAPHICS,    gfx_names,    gfx_prefixes,    gfx_words    },
};

/*
 * Support packages (libraries, bindings, fonts, dictionaries, locale packs,
 * docs ...) are not shown inside the user-facing categories.
 */
static gboolean is_support_package(const char *name)
{
    static const char *const prefixes[] = {
        "lib", "lib32-", "python-", "python2-", "perl-", "ruby-",
        "haskell-", "ocaml-", "php-", "nodejs-", "lua-", "lua51-", "lua52-",
        "lua53-", "lua54-", "ttf-", "otf-", "qt5-", "qt6-", "hunspell-",
        "aspell-", "hyphen-", "mythes-", "man-pages-", NULL
    };
    static const char *const suffixes[] = {
        "-docs", "-doc", "-debug", "-headers", "-devel", "-dev", "-static",
        "-locale", "-lang", NULL
    };

    for (int i = 0; prefixes[i]; i++) {
        if (g_str_has_prefix(name, prefixes[i])) {
            /* "libreoffice-*" is an application, not a library. */
            if (g_str_has_prefix(name, "libreoffice"))
                return FALSE;
            return TRUE;
        }
    }

    for (int i = 0; suffixes[i]; i++) {
        if (g_str_has_suffix(name, suffixes[i]))
            return TRUE;
    }

    if (strstr(name, "-i18n-") || strstr(name, "-l10n-"))
        return TRUE;

    return FALSE;
}

#define MAX_WORDS     96
#define MAX_WORD_LEN  32

typedef struct {
    char w[MAX_WORDS][MAX_WORD_LEN];
    int n;
} WordSet;

static void wordset_add_text(WordSet *ws, const char *text)
{
    char cur[MAX_WORD_LEN];
    int len = 0;
    gboolean overflow = FALSE;

    if (!text)
        return;

    for (const char *p = text; ; p++) {
        unsigned char c = (unsigned char)*p;

        if (c && isalnum(c)) {
            if (len < MAX_WORD_LEN - 1)
                cur[len++] = (char)tolower(c);
            else
                overflow = TRUE;
            continue;
        }

        if (len > 0 && !overflow && ws->n < MAX_WORDS) {
            cur[len] = '\0';
            memcpy(ws->w[ws->n], cur, (size_t)len + 1);
            ws->n++;
        }

        len = 0;
        overflow = FALSE;

        if (!c)
            break;
    }
}

static gboolean wordset_has_any(const WordSet *ws, const char *const *words)
{
    if (!words)
        return FALSE;

    for (int i = 0; i < ws->n; i++) {
        for (int j = 0; words[j]; j++) {
            if (strcmp(ws->w[i], words[j]) == 0)
                return TRUE;
        }
    }

    return FALSE;
}

guint logic_classify(const char *name, const char *desc)
{
    if (!name || !*name)
        return 0;

    guint mask = 0;
    gboolean support = is_support_package(name);
    WordSet ws;

    ws.n = 0;
    wordset_add_text(&ws, name);
    wordset_add_text(&ws, desc);

    for (int c = 0; c < LOGIC_CATEGORY_COUNT; c++) {
        const CategoryRule *r = &rules[c];
        gboolean hit = FALSE;

        for (int i = 0; r->names && r->names[i] && !hit; i++)
            hit = (strcmp(name, r->names[i]) == 0);

        for (int i = 0; r->prefixes && r->prefixes[i] && !hit; i++)
            hit = g_str_has_prefix(name, r->prefixes[i]);

        if (!hit && !support)
            hit = wordset_has_any(&ws, r->words);

        if (hit)
            mask |= r->bit;
    }

    return mask;
}


/* =========================================================
 * Progress detection
 * ========================================================= */

typedef struct {
    const char *needle;
    int floor_percent;
} StageFloor;

static const StageFloor stage_floors[] = {
    { "resolving dependencies",          10 },
    { "checking dependencies",           10 },
    { "looking for conflicting packages", 20 },
    { "Total Download Size",             30 },
    { "Total Installed Size",            30 },
    { "Total Removed Size",              40 },
    { "Retrieving packages",             30 },
    { "checking keys in keyring",        50 },
    { "checking keyring",                50 },
    { "checking package integrity",      55 },
    { "loading package files",           60 },
    { "checking for file conflicts",     65 },
    { "checking available disk space",   70 },
    { "Processing package changes",      75 },
    { "Running post-transaction hooks",  97 },
    { NULL, 0 }
};

/* Parses a leading "(n/m)". Returns TRUE on success. */
static gboolean parse_counter(const char *line, int *n, int *m)
{
    return sscanf(line, "(%d/%d)", n, m) == 2 && *n >= 1 && *m >= 1 && *n <= *m;
}

/* Returns the number in front of the last '%' of the line, or -1. */
static int parse_trailing_percent(const char *line)
{
    const char *pct = strrchr(line, '%');

    if (!pct)
        return -1;

    const char *d = pct;

    while (d > line && isdigit((unsigned char)d[-1]))
        d--;

    if (d == pct)
        return -1;

    long v = strtol(d, NULL, 10);

    if (v < 0 || v > 100)
        return -1;

    return (int)v;
}

int logic_progress_update(const char *line, int current_percent)
{
    int result = current_percent;

    if (!line || !*line)
        return current_percent;

    if (g_str_has_prefix(line, "Packages (") && result < 25)
        result = 25;

    for (int i = 0; stage_floors[i].needle; i++) {
        if (strstr(line, stage_floors[i].needle) &&
            result < stage_floors[i].floor_percent) {
            result = stage_floors[i].floor_percent;
        }
    }

    int n = 0, m = 0;
    gboolean has_counter = parse_counter(line, &n, &m);
    gboolean is_change_line =
        has_counter &&
        (strstr(line, ") installing ")   ||
         strstr(line, ") upgrading ")    ||
         strstr(line, ") removing ")     ||
         strstr(line, ") reinstalling ") ||
         strstr(line, ") downgrading "));

    if (is_change_line) {
        int pct = parse_trailing_percent(line);
        double frac;

        if (pct < 0)
            pct = 0;

        frac = ((n - 1) + pct / 100.0) / (double)m;

        int value = 75 + (int)(frac * 22.0);

        if (value > result)
            result = value;

    } else if (!has_counter && result < 50) {
        /* download progress line: "file  1.2 MiB  3 MiB/s 00:00 [###] 42%" */
        int pct = parse_trailing_percent(line);

        if (pct >= 0) {
            int value = 30 + (int)(pct * 0.2);

            if (value > result)
                result = value;
        }
    }

    if (result < current_percent)
        result = current_percent;

    if (result > 99)
        result = 99;

    return result;
}


/* =========================================================
 * Protected packages
 * ========================================================= */

gboolean logic_is_protected(const char *name, const char *extra_file)
{
    static const char *const fixed[] = {
        "base", "linux", "linux-lts", "linux-zen", "linux-hardened",
        "linux-firmware", "glibc", "gcc-libs", "pacman", "pacman-mirrorlist",
        "archlinux-keyring", "systemd", "systemd-libs", "systemd-sysvcompat",
        "bash", "coreutils", "filesystem", "util-linux", "util-linux-libs",
        "grub", "efibootmgr", "mkinitcpio", "sudo", "polkit", "shadow",
        "openssl", "gtk3", "glib2", "libalpm", "dbus", "pam", "sed",
        "grep", "findutils", "tar", "gzip", "xz", "zstd", "ncurses",
        "readline", "hel-store", "helwan-keyring", "helwan-mirrorlist",
        NULL
    };

    if (!name || !*name)
        return FALSE;

    for (int i = 0; fixed[i]; i++) {
        if (strcmp(name, fixed[i]) == 0)
            return TRUE;
    }

    /* Any kernel flavour, but not headers/docs. */
    if (g_str_has_prefix(name, "linux-") &&
        !g_str_has_suffix(name, "-headers") &&
        !g_str_has_suffix(name, "-docs")) {
        return TRUE;
    }

    if (extra_file) {
        FILE *f = fopen(extra_file, "r");

        if (f) {
            char line[256];
            gboolean found = FALSE;

            while (!found && fgets(line, sizeof(line), f)) {
                g_strstrip(line);

                if (!*line || *line == '#')
                    continue;

                found = (strcmp(line, name) == 0);
            }

            fclose(f);

            if (found)
                return TRUE;
        }
    }

    return FALSE;
}


/* =========================================================
 * Misc
 * ========================================================= */

char *logic_format_size(gint64 bytes)
{
    if (bytes < 0)
        bytes = 0;

    return g_format_size_full((guint64)bytes, G_FORMAT_SIZE_IEC_UNITS);
}
