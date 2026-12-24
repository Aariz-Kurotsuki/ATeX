#define _DEFAULT_SOURCE
#include "ui/portal.h"

#include <string.h>

#include <gio/gio.h>
#include <gtk/gtk.h>

#include "core/error.h"
#include "ui/chooser.h"
#include "ui/debug.h"
#include "ui/ui.h"

#define ATX_PORTAL_NAME "org.freedesktop.impl.portal.desktop.atex"
#define ATX_PORTAL_PATH "/org/freedesktop/portal/desktop"

static const char fc_xml[] =
    "<node>"
    " <interface name='org.freedesktop.impl.portal.FileChooser'>"
    "  <method name='OpenFile'>"
    "   <arg type='o' name='handle' direction='in'/>"
    "   <arg type='s' name='app_id' direction='in'/>"
    "   <arg type='s' name='parent_window' direction='in'/>"
    "   <arg type='s' name='title' direction='in'/>"
    "   <arg type='a{sv}' name='options' direction='in'/>"
    "   <arg type='u' name='response' direction='out'/>"
    "   <arg type='a{sv}' name='results' direction='out'/>"
    "  </method>"
    "  <method name='SaveFile'>"
    "   <arg type='o' name='handle' direction='in'/>"
    "   <arg type='s' name='app_id' direction='in'/>"
    "   <arg type='s' name='parent_window' direction='in'/>"
    "   <arg type='s' name='title' direction='in'/>"
    "   <arg type='a{sv}' name='options' direction='in'/>"
    "   <arg type='u' name='response' direction='out'/>"
    "   <arg type='a{sv}' name='results' direction='out'/>"
    "  </method>"
    " </interface>"
    "</node>";

static const char request_xml[] =
    "<node>"
    " <interface name='org.freedesktop.impl.portal.Request'>"
    "  <method name='Close'/>"
    " </interface>"
    "</node>";

typedef struct {
    GDBusConnection *conn;
    const AtxDirs *dirs;
    AtxConfig cfg;
    GDBusNodeInfo *fc_node;
    GDBusNodeInfo *request_node;
    GDBusInterfaceInfo *fc_iface;
    GDBusInterfaceInfo *request_iface;
    guint fc_reg_id;
    guint owner_id;
    bool owns_name;
    bool name_lost;
    bool standalone;
} Portal;

static Portal *g_portal = NULL;

static void on_request_method(GDBusConnection *connection,
                              const gchar *sender, const gchar *object_path,
                              const gchar *interface_name,
                              const gchar *method_name, GVariant *parameters,
                              GDBusMethodInvocation *invocation,
                              gpointer user_data) {
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    (void)parameters;
    (void)user_data;
    if (strcmp(method_name, "Close") == 0) {
        atx_ui_debug("portal: Request.Close");
        atx_chooser_cancel_active();
    }
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static const GDBusInterfaceVTable request_vtable = {
    on_request_method, NULL, NULL, {0}};

static void reply_paths(GDBusMethodInvocation *invocation, char **paths) {
    GVariantBuilder rb;
    g_variant_builder_init(&rb, G_VARIANT_TYPE("a{sv}"));
    guint32 response = 1;
    if (paths && paths[0]) {
        GVariantBuilder ub;
        g_variant_builder_init(&ub, G_VARIANT_TYPE("as"));
        for (char **it = paths; it && *it; it++) {
            char *uri = g_filename_to_uri(*it, NULL, NULL);
            if (uri) {
                g_variant_builder_add(&ub, "s", uri);
                g_free(uri);
            }
        }
        GVariant *uris = g_variant_builder_end(&ub);
        if (g_variant_n_children(uris) > 0) {
            g_variant_builder_add(&rb, "{sv}", "uris", uris);
            response = 0;
        } else {
            g_variant_unref(g_variant_ref_sink(uris));
        }
    }
    GVariant *results = g_variant_builder_end(&rb);
    g_dbus_method_invocation_return_value(
        invocation, g_variant_new("(u@a{sv})", response, results));
}

static char *option_current_folder(GVariant *opts) {
    if (!opts) return NULL;
    GVariant *cf =
        g_variant_lookup_value(opts, "current_folder", G_VARIANT_TYPE("ay"));
    if (!cf) return NULL;
    char *folder = NULL;
    gsize size = g_variant_get_size(cf);
    if (size > 0) {
        const char *data = g_variant_get_data(cf);
        if (data) {
            gsize len = strnlen(data, size);
            if (len > 0) folder = g_strndup(data, len);
        }
    }
    g_variant_unref(cf);
    return folder;
}

static void handle_file_method(Portal *p, GVariant *parameters,
                               GDBusMethodInvocation *invocation, bool save) {
    const gchar *handle = NULL;
    const gchar *app_id = NULL;
    const gchar *parent_window = NULL;
    const gchar *title = NULL;
    GVariant *opts = NULL;
    g_variant_get(parameters, "(&o&s&s&s@a{sv})", &handle, &app_id,
                  &parent_window, &title, &opts);
    const gchar *accept_label = NULL;
    const gchar *current_name = NULL;
    gboolean multiple = FALSE;
    gboolean directory = FALSE;
    if (opts) {
        g_variant_lookup(opts, "accept_label", "&s", &accept_label);
        g_variant_lookup(opts, "current_name", "&s", &current_name);
        g_variant_lookup(opts, "multiple", "b", &multiple);
        g_variant_lookup(opts, "directory", "b", &directory);
    }
    char *folder = option_current_folder(opts);
    atx_ui_debug("portal: %s app_id=%s parent=%s title=%s dir=%d multi=%d "
                 "initial=%s",
                 save ? "SaveFile" : "OpenFile", app_id ? app_id : "",
                 parent_window ? parent_window : "", title ? title : "",
                 directory ? 1 : 0, multiple ? 1 : 0,
                 folder && folder[0] ? folder : "(default)");

    if (atx_chooser_active()) {
        atx_ui_debug("portal: request rejected, chooser already active");
        reply_paths(invocation, NULL);
        g_free(folder);
        if (opts) g_variant_unref(opts);
        return;
    }

    /* Pick up theme/layout changes made in the main explorer without
     * keeping the long-lived portal process stuck on its startup config. */
    AtxConfig live_cfg;
    AtxError cfg_err;
    atx_error_clear(&cfg_err);
    if (atx_config_load(&live_cfg, p->dirs, &cfg_err) != 0) {
        atx_config_init(&live_cfg);
        atx_error_clear(&cfg_err);
    }
    p->cfg = live_cfg;
    atx_ui_install_theme(&p->cfg);

    guint req_reg_id = 0;
    if (handle && g_variant_is_object_path(handle) && p->request_iface) {
        GError *rerr = NULL;
        req_reg_id = g_dbus_connection_register_object(
            p->conn, handle, p->request_iface, &request_vtable, NULL, NULL,
            &rerr);
        if (rerr) g_clear_error(&rerr);
    }

    AtxChooserMode mode;
    if (save)
        mode = ATX_CHOOSER_SAVE;
    else if (directory)
        mode = ATX_CHOOSER_FOLDER;
    else
        mode = ATX_CHOOSER_FILE;

    AtxChooserOptions o = {
        .parent = NULL,
        .dirs = p->dirs,
        .cfg = &p->cfg,
        .title = title,
        .initial_path = folder,
        .mode = mode,
        .accept_label = accept_label,
        .suggested_name = current_name,
        .multiple = multiple && mode == ATX_CHOOSER_FILE,
    };
    char **paths = atx_chooser_run_paths(&o);
    size_t npaths = 0;
    if (paths)
        while (paths[npaths]) npaths++;
    atx_ui_debug("portal: %s result=%zu path=%s",
                 save ? "SaveFile" : "OpenFile", npaths,
                 npaths > 0 && paths && paths[0] ? paths[0] : "(canceled)");
    reply_paths(invocation, paths);
    g_strfreev(paths);

    if (req_reg_id > 0)
        g_dbus_connection_unregister_object(p->conn, req_reg_id);
    g_free(folder);
    if (opts) g_variant_unref(opts);
}

static void on_file_method(GDBusConnection *connection, const gchar *sender,
                           const gchar *object_path, const gchar *iface,
                           const gchar *method_name, GVariant *parameters,
                           GDBusMethodInvocation *invocation,
                           gpointer user_data) {
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)iface;
    Portal *p = user_data;
    if (!p) {
        reply_paths(invocation, NULL);
        return;
    }
    if (strcmp(method_name, "OpenFile") == 0)
        handle_file_method(p, parameters, invocation, false);
    else if (strcmp(method_name, "SaveFile") == 0)
        handle_file_method(p, parameters, invocation, true);
    else
        reply_paths(invocation, NULL);
}

static const GDBusInterfaceVTable fc_vtable = {
    on_file_method, NULL, NULL, {0}};

static void on_name_lost(GDBusConnection *connection, const gchar *name,
                         gpointer user_data) {
    (void)connection;
    (void)name;
    Portal *p = user_data;
    if (!p) return;
    atx_ui_debug("portal: bus name lost (%s)", name ? name : "");
    p->owns_name = false;
    p->name_lost = true;
    if (p->standalone) gtk_main_quit();
}

static void on_name_acquired(GDBusConnection *connection, const gchar *name,
                             gpointer user_data) {
    (void)connection;
    (void)name;
    Portal *p = user_data;
    if (p) {
        atx_ui_debug("portal: bus name acquired (%s)", name ? name : "");
        p->owns_name = true;
        p->name_lost = false;
    }
}

static void portal_free(Portal *p) {
    if (!p) return;
    if (p->owner_id) g_bus_unown_name(p->owner_id);
    if (p->fc_reg_id && p->conn)
        g_dbus_connection_unregister_object(p->conn, p->fc_reg_id);
    if (p->conn) g_object_unref(p->conn);
    if (p->fc_node) g_dbus_node_info_unref(p->fc_node);
    if (p->request_node) g_dbus_node_info_unref(p->request_node);
    g_free(p);
}

static int portal_start(const AtxDirs *dirs, const AtxConfig *cfg,
                        bool standalone) {
    if (g_portal) return 0;
    if (!g_getenv("DBUS_SESSION_BUS_ADDRESS")) {
        atx_ui_debug("portal: no session bus");
        return -1;
    }
    GError *err = NULL;
    GDBusConnection *conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!conn) {
        atx_ui_debug("portal: session bus connect failed: %s",
                     err && err->message ? err->message : "error");
        if (err) g_clear_error(&err);
        return -1;
    }
    Portal *p = g_new0(Portal, 1);
    p->conn = conn;
    p->dirs = dirs;
    if (cfg)
        p->cfg = *cfg;
    else
        atx_config_init(&p->cfg);
    p->standalone = standalone;
    p->fc_node = g_dbus_node_info_new_for_xml(fc_xml, &err);
    if (!p->fc_node || !p->fc_node->interfaces[0]) {
        if (err) g_clear_error(&err);
        if (p->fc_node) g_dbus_node_info_unref(p->fc_node);
        g_free(p);
        g_object_unref(conn);
        return -1;
    }
    p->request_node = g_dbus_node_info_new_for_xml(request_xml, &err);
    if (!p->request_node || !p->request_node->interfaces[0]) {
        if (err) g_clear_error(&err);
        g_dbus_node_info_unref(p->fc_node);
        if (p->request_node) g_dbus_node_info_unref(p->request_node);
        g_free(p);
        g_object_unref(conn);
        return -1;
    }
    p->fc_iface = p->fc_node->interfaces[0];
    p->request_iface = p->request_node->interfaces[0];
    p->fc_reg_id = g_dbus_connection_register_object(
        p->conn, ATX_PORTAL_PATH, p->fc_iface, &fc_vtable, p, NULL, &err);
    if (!p->fc_reg_id) {
        if (err) g_clear_error(&err);
        portal_free(p);
        return -1;
    }
    p->owner_id = g_bus_own_name_on_connection(
        p->conn, ATX_PORTAL_NAME, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
        on_name_acquired, on_name_lost, p, NULL);
    atx_ui_debug("portal: registering %s standalone=%d", ATX_PORTAL_NAME,
                 standalone ? 1 : 0);
    g_portal = p;
    return 0;
}

int atx_portal_attach(const AtxDirs *dirs, const AtxConfig *cfg) {
    if (g_portal) return 0;
    return portal_start(dirs, cfg, false);
}

void atx_portal_detach(void) {
    if (!g_portal) return;
    Portal *p = g_portal;
    g_portal = NULL;
    portal_free(p);
}

int atx_portal_run(void) {
    int argc = 0;
    char **argv = NULL;
    gtk_init(&argc, &argv);
    AtxDirs dirs;
    AtxError err;
    atx_error_clear(&err);
    if (atx_dirs_init(&dirs, &err) != 0) {
        atx_ui_debug("portal: dirs init failed: %s",
                     err.message[0] ? err.message : "error");
        return 1;
    }
    AtxConfig cfg;
    if (atx_config_load(&cfg, &dirs, &err) != 0) {
        atx_config_init(&cfg);
        atx_error_clear(&err);
    }
    atx_ui_install_theme(&cfg);
    if (portal_start(&dirs, &cfg, true) != 0) {
        atx_ui_debug("portal: start failed");
        atx_dirs_free(&dirs);
        return 1;
    }
    gtk_main();
    Portal *p = g_portal;
    bool lost = p ? p->name_lost : true;
    atx_portal_detach();
    atx_dirs_free(&dirs);
    return lost ? 1 : 0;
}
