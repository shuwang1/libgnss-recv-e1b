#include "sigmf_meta.h"
#include "config_parser.h"
#include "cJSON.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle)
        return 0;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nlen)
            return 1;
    }
    return 0;
}

static cJSON *read_meta_json(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    char *raw = (char *)malloc((size_t)sz + 1);
    if (!raw) {
        fclose(fp);
        return NULL;
    }
    size_t nr = fread(raw, 1, (size_t)sz, fp);
    fclose(fp);
    raw[nr] = '\0';
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    return root;
}

e1b_modulation_t e1b_sigmf_detect_modulation(const char *meta_path)
{
    if (!meta_path || !meta_path[0])
        return E1B_MOD_BOC11;

    Sigmf_Meta_Config_t meta;
    memset(&meta, 0, sizeof(meta));
    if (parse_simulation_config(meta_path, &meta)) {
        for (int c = 0; c < meta.num_constellations; c++) {
            for (int s = 0; s < meta.constellations[c].num_signals; s++) {
                if (contains_ci(meta.constellations[c].signals[s], "CBOC"))
                    return E1B_MOD_CBOC;
            }
        }
    }

    cJSON *root = read_meta_json(meta_path);
    if (!root)
        return E1B_MOD_BOC11;
    cJSON *global = cJSON_GetObjectItemCaseSensitive(root, "global");
    if (global) {
        cJSON *sim = cJSON_GetObjectItemCaseSensitive(global, "gnss_sim:config");
        if (cJSON_IsObject(sim)) {
            cJSON *mod = cJSON_GetObjectItemCaseSensitive(sim, "modulation");
            if (cJSON_IsString(mod) && contains_ci(mod->valuestring, "CBOC")) {
                cJSON_Delete(root);
                return E1B_MOD_CBOC;
            }
        }
        cJSON *desc = cJSON_GetObjectItemCaseSensitive(global, "core:description");
        if (cJSON_IsString(desc) && contains_ci(desc->valuestring, "CBOC")) {
            cJSON_Delete(root);
            return E1B_MOD_CBOC;
        }
    }
    cJSON_Delete(root);
    return E1B_MOD_BOC11;
}
