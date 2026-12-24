#include "fs/entry.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

const char *atx_entry_kind_name(AtxEntryKind kind) {
    switch (kind) {
        case ATX_KIND_FILE: return "file";
        case ATX_KIND_DIR: return "directory";
        case ATX_KIND_SYMLINK: return "symlink";
        case ATX_KIND_FIFO: return "fifo";
        case ATX_KIND_SOCKET: return "socket";
        case ATX_KIND_CHARDEV: return "char-device";
        case ATX_KIND_BLOCKDEV: return "block-device";
        case ATX_KIND_OTHER: return "other";
        case ATX_KIND_UNKNOWN: break;
    }
    return "unknown";
}

AtxEntryKind atx_entry_kind_from_mode(mode_t mode) {
    if (S_ISREG(mode)) return ATX_KIND_FILE;
    if (S_ISDIR(mode)) return ATX_KIND_DIR;
    if (S_ISLNK(mode)) return ATX_KIND_SYMLINK;
    if (S_ISFIFO(mode)) return ATX_KIND_FIFO;
    if (S_ISSOCK(mode)) return ATX_KIND_SOCKET;
    if (S_ISCHR(mode)) return ATX_KIND_CHARDEV;
    if (S_ISBLK(mode)) return ATX_KIND_BLOCKDEV;
    return ATX_KIND_OTHER;
}


void atx_format_size(uint64_t bytes, char *buf, size_t n) {
    if (!buf || n == 0) return;
    if (bytes < 1024) {
        snprintf(buf, n, "%llu B", (unsigned long long)bytes);
        return;
    }
    static const char *const units[] = {"KB", "MB", "GB", "TB", "PB"};
    double v = (double)bytes / 1024.0;
    size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof units / sizeof units[0]) {
        v /= 1024.0;
        u++;
    }
    snprintf(buf, n, "%.1f %s", v, units[u]);
}

static const char *file_ext(const char *name, char *ext, size_t extn) {
    if (!name) return NULL;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base || dot[1] == '\0') return NULL;
    size_t len = 0;
    for (const char *p = dot + 1; *p && len + 1 < extn; p++) {
        unsigned char c = (unsigned char)*p;
        if (!isalnum(c) && c != '+' && c != '-' && c != '_') return NULL;
        ext[len++] = (char)tolower(c);
    }
    if (len == 0) return NULL;
    ext[len] = '\0';
    return ext;
}

typedef struct {
    const char *ext;
    const char *label;
    const char *icon;
} TypeInfo;

static const TypeInfo type_table[] = {
    {"zip", "ZIP archive", "package-x-generic"},
    {"tar", "TAR archive", "package-x-generic"},
    {"gz", "GZ archive", "package-x-generic"},
    {"tgz", "TGZ archive", "package-x-generic"},
    {"bz2", "BZ2 archive", "package-x-generic"},
    {"xz", "XZ archive", "package-x-generic"},
    {"7z", "7Z archive", "package-x-generic"},
    {"rar", "RAR archive", "package-x-generic"},
    {"png", "PNG image", "image-x-generic"},
    {"jpg", "JPEG image", "image-x-generic"},
    {"jpeg", "JPEG image", "image-x-generic"},
    {"gif", "GIF image", "image-x-generic"},
    {"bmp", "BMP image", "image-x-generic"},
    {"webp", "WebP image", "image-x-generic"},
    {"svg", "SVG image", "image-x-generic"},
    {"ico", "Icon file", "image-x-generic"},
    {"mp3", "MP3 audio", "audio-x-generic"},
    {"flac", "FLAC audio", "audio-x-generic"},
    {"wav", "WAV audio", "audio-x-generic"},
    {"ogg", "OGG audio", "audio-x-generic"},
    {"m4a", "M4A audio", "audio-x-generic"},
    {"mp4", "MP4 video", "video-x-generic"},
    {"mkv", "MKV video", "video-x-generic"},
    {"avi", "AVI video", "video-x-generic"},
    {"mov", "MOV video", "video-x-generic"},
    {"webm", "WebM video", "video-x-generic"},
    {"pdf", "PDF document", "application-pdf"},
    {"txt", "Text document", "text-x-generic"},
    {"log", "Log file", "text-x-generic"},
    {"md", "Markdown document", "text-x-generic"},
    {"doc", "Word document", "x-office-document"},
    {"docx", "Word document", "x-office-document"},
    {"odt", "ODT document", "x-office-document"},
    {"xls", "Excel spreadsheet", "x-office-spreadsheet"},
    {"xlsx", "Excel spreadsheet", "x-office-spreadsheet"},
    {"ods", "ODS spreadsheet", "x-office-spreadsheet"},
    {"csv", "CSV spreadsheet", "x-office-spreadsheet"},
    {"ppt", "PowerPoint presentation", "x-office-presentation"},
    {"pptx", "PowerPoint presentation", "x-office-presentation"},
    {"odp", "ODP presentation", "x-office-presentation"},
    {"c", "C source", "text-x-script"},
    {"h", "C header", "text-x-script"},
    {"cpp", "C++ source", "text-x-script"},
    {"cc", "C++ source", "text-x-script"},
    {"hpp", "C++ header", "text-x-script"},
    {"py", "Python script", "text-x-script"},
    {"sh", "Shell script", "text-x-script"},
    {"js", "JavaScript", "text-x-script"},
    {"json", "JSON file", "text-x-generic"},
    {"xml", "XML file", "text-x-generic"},
    {"html", "HTML document", "text-html"},
    {"htm", "HTML document", "text-html"},
    {"css", "CSS stylesheet", "text-x-generic"},
    {"iso", "Disk image", "application-x-cd-image"},
    {"deb", "Debian package", "package-x-generic"},
    {"rpm", "RPM package", "package-x-generic"},
    {"appimage", "AppImage application", "application-x-executable"},
    {"exe", "Windows application", "application-x-executable"},
    {"ttf", "TrueType font", "font-x-generic"},
    {"otf", "OpenType font", "font-x-generic"},
    {"desktop", "Desktop entry", "text-x-generic"},
};

static const TypeInfo *type_info_for(const char *name) {
    char ext[32];
    if (!file_ext(name, ext, sizeof ext)) return NULL;
    for (size_t i = 0; i < sizeof type_table / sizeof type_table[0]; i++) {
        if (strcmp(ext, type_table[i].ext) == 0) return &type_table[i];
    }
    return NULL;
}

void atx_entry_type_label(const char *name, AtxEntryKind kind, bool known,
                          char *buf, size_t n) {
    if (!buf || n == 0) return;
    if (!known && kind == ATX_KIND_UNKNOWN) {
        snprintf(buf, n, "File");
        return;
    }
    switch (kind) {
        case ATX_KIND_DIR:
            snprintf(buf, n, "File folder");
            return;
        case ATX_KIND_SYMLINK:
            snprintf(buf, n, "Symbolic link");
            return;
        case ATX_KIND_FIFO:
            snprintf(buf, n, "Pipe");
            return;
        case ATX_KIND_SOCKET:
            snprintf(buf, n, "Socket");
            return;
        case ATX_KIND_CHARDEV:
            snprintf(buf, n, "Character device");
            return;
        case ATX_KIND_BLOCKDEV:
            snprintf(buf, n, "Block device");
            return;
        default:
            break;
    }
    const TypeInfo *ti = type_info_for(name);
    if (ti) {
        snprintf(buf, n, "%s", ti->label);
        return;
    }
    char ext[32];
    if (file_ext(name, ext, sizeof ext)) {
        char upper[32];
        size_t i = 0;
        for (; ext[i] && i + 1 < sizeof upper; i++)
            upper[i] = (char)toupper((unsigned char)ext[i]);
        upper[i] = '\0';
        snprintf(buf, n, "%s file", upper);
        return;
    }
    snprintf(buf, n, "File");
}

const char *atx_entry_icon_name(const char *name, AtxEntryKind kind,
                                bool known) {
    if (!known && kind == ATX_KIND_UNKNOWN) return "text-x-generic";
    switch (kind) {
        case ATX_KIND_DIR: return "folder";
        case ATX_KIND_SYMLINK: return "emblem-symbolic-link";
        case ATX_KIND_FIFO:
        case ATX_KIND_SOCKET: return "utilities-terminal";
        case ATX_KIND_CHARDEV:
        case ATX_KIND_BLOCKDEV: return "drive-harddisk";
        case ATX_KIND_FILE: {
            const TypeInfo *ti = type_info_for(name);
            return ti ? ti->icon : "text-x-generic";
        }
        default: return "text-x-generic";
    }
}


bool atx_entry_is_image_name(const char *name) {
    char ext[32];
    if (!file_ext(name, ext, sizeof ext)) return false;
    static const char *const image_exts[] = {
        "png", "jpg", "jpeg", "jpe", "jfif", "gif", "bmp", "webp",
        "tif", "tiff", "svg", "ico", "ppm", "pgm", "pbm", "pnm",
        "tga", "xpm", "xbm",
    };
    for (size_t i = 0; i < sizeof image_exts / sizeof image_exts[0]; i++) {
        if (strcmp(ext, image_exts[i]) == 0) return true;
    }
    return false;
}
