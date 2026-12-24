#include "model/foldericons.h"

#include <stddef.h>

typedef struct {
    const char *name;
    const char *icon;
    const char *symbolic;
} FolderIconMap;

static const FolderIconMap folder_icons[] = {
    {"Desktop", "user-desktop", "user-desktop-symbolic"},
    {"Documents", "folder-documents", "folder-documents-symbolic"},
    {"Document", "folder-documents", "folder-documents-symbolic"},
    {"Downloads", "folder-download", "folder-download-symbolic"},
    {"Download", "folder-download", "folder-download-symbolic"},
    {"Music", "folder-music", "folder-music-symbolic"},
    {"Pictures", "folder-pictures", "folder-pictures-symbolic"},
    {"Picture", "folder-pictures", "folder-pictures-symbolic"},
    {"Photos", "folder-pictures", "folder-pictures-symbolic"},
    {"Videos", "folder-videos", "folder-videos-symbolic"},
    {"Video", "folder-videos", "folder-videos-symbolic"},
    {"Movies", "folder-videos", "folder-videos-symbolic"},
    {"Projects", "folder-projects", "folder-projects-symbolic"},
    {"Project", "folder-projects", "folder-projects-symbolic"},
    {"Public", "folder-publicshare", "folder-publicshare-symbolic"},
    {"Templates", "folder-templates", "folder-templates-symbolic"},
    {"Template", "folder-templates", "folder-templates-symbolic"},
    {"Home", "user-home", "user-home-symbolic"},
    {"Trash", "user-trash", "user-trash-symbolic"},
    {".Trash", "user-trash", "user-trash-symbolic"},
    {"Bookmarks", "user-bookmarks", "user-bookmarks-symbolic"},
};

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int name_matches(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (; *a && *b; a++, b++) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
    }
    return *a == '\0' && *b == '\0';
}

static const FolderIconMap *find_name(const char *name) {
    if (!name || !name[0]) return NULL;
    for (size_t i = 0; i < sizeof folder_icons / sizeof folder_icons[0]; i++) {
        if (name_matches(name, folder_icons[i].name)) return &folder_icons[i];
    }
    return NULL;
}

const char *atx_folder_icon_for_name(const char *name) {
    const FolderIconMap *m = find_name(name);
    return m ? m->icon : NULL;
}

const char *atx_folder_symbolic_icon_for_name(const char *name) {
    const FolderIconMap *m = find_name(name);
    return m ? m->symbolic : NULL;
}
