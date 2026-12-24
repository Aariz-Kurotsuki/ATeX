#ifndef ATX_MODEL_FOLDERICONS_H
#define ATX_MODEL_FOLDERICONS_H

/* Dedicated colorful (Adwaita) icon for a folder basename. Matching ignores
 * ASCII case. Returns NULL when the name has no dedicated icon. */
const char *atx_folder_icon_for_name(const char *name);

/* Symbolic variant used by sidebar rows and the title tab. */
const char *atx_folder_symbolic_icon_for_name(const char *name);

#endif
