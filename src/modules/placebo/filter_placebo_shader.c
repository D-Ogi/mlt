/*
 * filter_placebo_shader.c -- custom .hook shader loader via libplacebo
 * Copyright (C) 2025-2026 D-Ogi
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "convert.h"
#include "gpu_context.h"

#include <framework/mlt_filter.h>
#include <framework/mlt_frame.h>
#include <framework/mlt_log.h>
#include <framework/mlt_profile.h>

#include <libplacebo/gpu.h>
#include <libplacebo/renderer.h>
#include <libplacebo/shaders/custom.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
/* MSVC marks stat() as deprecated; _stat is the replacement */
#include <sys/stat.h>
#define stat_func _stat
#define stat_struct _stat
#else
#include <sys/stat.h>
#define stat_func stat
#define stat_struct stat
#endif

/* Maximum curve points supported by shader (must match shader definition) */
#define MAX_CURVE_POINTS 16

#ifdef _MSC_VER
#define strtok_r strtok_s
#define strdup _strdup
#endif

/* ---- Base64 decoder (RFC 4648) ---- */
static const unsigned char b64_table[256] = {
    ['A'] = 0,  ['B'] = 1,  ['C'] = 2,  ['D'] = 3,  ['E'] = 4,  ['F'] = 5,  ['G'] = 6,  ['H'] = 7,
    ['I'] = 8,  ['J'] = 9,  ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15,
    ['Q'] = 16, ['R'] = 17, ['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23,
    ['Y'] = 24, ['Z'] = 25, ['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31,
    ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39,
    ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44, ['t'] = 45, ['u'] = 46, ['v'] = 47,
    ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54, ['3'] = 55,
    ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63,
};

/* Decode base64 in-place. Returns decoded length, or -1 on error. */
static long b64_decode(const char *src, size_t src_len, char *dst)
{
    size_t i = 0;
    long out = 0;
    while (i < src_len) {
        /* skip whitespace / padding */
        if (src[i] == '=' || src[i] == '\n' || src[i] == '\r' || src[i] == ' ') {
            i++;
            continue;
        }
        if (i + 1 >= src_len)
            break;
        unsigned int a = b64_table[(unsigned char) src[i]];
        unsigned int b = b64_table[(unsigned char) src[i + 1]];
        unsigned int c = (i + 2 < src_len && src[i + 2] != '=')
                             ? b64_table[(unsigned char) src[i + 2]]
                             : 0;
        unsigned int d = (i + 3 < src_len && src[i + 3] != '=')
                             ? b64_table[(unsigned char) src[i + 3]]
                             : 0;
        dst[out++] = (char) ((a << 2) | (b >> 4));
        if (i + 2 < src_len && src[i + 2] != '=')
            dst[out++] = (char) (((b & 0xF) << 4) | (c >> 2));
        if (i + 3 < src_len && src[i + 3] != '=')
            dst[out++] = (char) (((c & 0x3) << 6) | d);
        i += 4;
    }
    dst[out] = '\0';
    return out;
}

/* Private data stored on the filter */
typedef struct
{
    const struct pl_hook *hooks[1]; /* parsed shader hook (single) */
    int num_hooks;
    char *loaded_path;   /* path that was loaded */
    time_t loaded_mtime; /* mtime when last loaded */
    char *loaded_text;   /* inline text that was loaded */
} shader_private;

/* Destructor registered via mlt_properties_set_data; handles both normal
 * filter teardown and early destruction if the filter is removed mid-session. */
static void shader_private_destroy(void *ptr)
{
    shader_private *priv = (shader_private *) ptr;
    if (!priv)
        return;
    if (priv->hooks[0])
        pl_mpv_user_shader_destroy(&priv->hooks[0]);
    priv->num_hooks = 0;
    free(priv->loaded_path);
    priv->loaded_path = NULL;
    free(priv->loaded_text);
    priv->loaded_text = NULL;
    free(priv);
}

/* Read entire file into malloc'd string; caller must free. */
static char *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (len <= 0 || len > 10 * 1024 * 1024) { /* sanity limit for shader files */
        fclose(f);
        return NULL;
    }

    char *buf = malloc(len + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if ((long) fread(buf, 1, len, f) != len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[len] = '\0';
    fclose(f);

    if (out_len)
        *out_len = (size_t) len;
    return buf;
}

static time_t file_mtime(const char *path)
{
    struct stat_struct st;
    if (stat_func(path, &st) == 0)
        return st.st_mtime;
    return 0;
}

/* ---------- Shader parameter override ----------
 *
 * libplacebo's pl_hook exposes tunable DYNAMIC parameters (declared via
 * //!PARAM + //!TYPE DYNAMIC in the shader source).  After parsing, each
 * parameter lives in hook->parameters[] with a mutable data pointer
 * (par->data->f / .i / .u) that can be written before every render call.
 *
 * The NLE (Kdenlive) stores user values as MLT animated properties with
 * the prefix "shader_param." — e.g. "shader_param.color_r".  Animated
 * properties use MLT's keyframe string format ("0=200;50=100"), so we
 * must resolve them at the current frame position via the anim_get API.
 * Using plain atof() would parse only the frame number before '=' and
 * return the wrong value.
 *
 * Parameters that the user has not touched are absent from MLT properties;
 * those keep the defaults baked into the //!PARAM block by libplacebo. */
/* Helper: find a float hook parameter by name and set its value. */
static void set_hook_float(const struct pl_hook *hook,
                           const char *name, float value)
{
    for (int j = 0; j < hook->num_parameters; j++) {
        const struct pl_hook_par *par = &hook->parameters[j];
        if (strcmp(par->name, name) == 0 && par->data
            && par->type == PL_VAR_FLOAT) {
            par->data->f = value;
            return;
        }
    }
}

/* Try to parse a Kdenlive hex color string (0xRRGGBBaa or #aaRRGGBB)
 * and distribute R, G, B to shader params named <base>_r, _g, _b.
 * Returns 1 if parsed as color, 0 otherwise. */
static int try_apply_color_param(const struct pl_hook *hook,
                                 const char *param_name,
                                 const char *val_str)
{
    if (!val_str)
        return 0;

    unsigned int hex = 0;
    int is_color = 0;

    if (val_str[0] == '0' && (val_str[1] == 'x' || val_str[1] == 'X')
        && strlen(val_str) >= 8) {
        /* Kdenlive format: 0xRRGGBBaa */
        sscanf(val_str + 2, "%x", &hex);
        is_color = 1;
    } else if (val_str[0] == '#' && strlen(val_str) >= 7) {
        /* CSS-style: #RRGGBB or #aaRRGGBB */
        if (strlen(val_str) >= 9) {
            sscanf(val_str + 1, "%x", &hex);
            /* #aaRRGGBB → reorder to RRGGBBaa */
            unsigned int a = (hex >> 24) & 0xFF;
            unsigned int r = (hex >> 16) & 0xFF;
            unsigned int g = (hex >> 8) & 0xFF;
            unsigned int b = hex & 0xFF;
            hex = (r << 24) | (g << 16) | (b << 8) | a;
        } else {
            sscanf(val_str + 1, "%x", &hex);
            hex = (hex << 8) | 0xFF; /* add full alpha */
        }
        is_color = 1;
    }

    if (!is_color)
        return 0;

    float r = (float)((hex >> 24) & 0xFF);
    float g = (float)((hex >> 16) & 0xFF);
    float b = (float)((hex >> 8) & 0xFF);

    /* Build suffixed names: param_name + "_r" / "_g" / "_b" */
    size_t base_len = strlen(param_name);
    char suffixed[256];
    if (base_len + 3 >= sizeof(suffixed))
        return 0;

    memcpy(suffixed, param_name, base_len);
    suffixed[base_len] = '_';

    suffixed[base_len + 1] = 'r';
    suffixed[base_len + 2] = '\0';
    set_hook_float(hook, suffixed, r);

    suffixed[base_len + 1] = 'g';
    set_hook_float(hook, suffixed, g);

    suffixed[base_len + 1] = 'b';
    set_hook_float(hook, suffixed, b);

    return 1;
}

/* Parse bezier_spline curve string and expand to individual point parameters.
 * Bezier spline format: "hl_x;hl_y#pt_x;pt_y#hr_x;hr_y|hl_x;hl_y#pt_x;pt_y#hr_x;hr_y|..."
 * where | separates segments, each segment has 3 parts: handle_left # point # handle_right
 * We extract only the center points (pt_x, pt_y).
 * Expands to: {name}_num_points=N, {name}_p0_x=pt0_x, {name}_p0_y=pt0_y, ...
 * Returns number of points parsed, or 0 on error.
 */
static int parse_and_expand_curve(const struct pl_hook *hook, const char *curve_data,
                                  const char *base_name)
{
    if (!hook || !curve_data || !base_name || !*curve_data)
        return 0;

    /* Count segments (number of | + 1) */
    int num_segments = 1;
    for (const char *p = curve_data; *p; p++) {
        if (*p == '|') num_segments++;
    }
    if (num_segments > MAX_CURVE_POINTS)
        num_segments = MAX_CURVE_POINTS;

    char *curve_copy = strdup(curve_data);
    if (!curve_copy) return 0;

    /* Parse each segment to extract the center point */
    char *saveptr_seg = NULL;
    char *segment = strtok_r(curve_copy, "|", &saveptr_seg);
    int pt_idx = 0;
    char param_name[256];

    while (segment && pt_idx < num_segments) {
        /* Each segment has format: "hl_x;hl_y#pt_x;pt_y#hr_x;hr_y" or just "x;y" */
        /* We need the center part (index 1 if split by #, or index 0 if no #) */
        char *part_copy = strdup(segment);
        if (!part_copy) break;

        char *saveptr_part = NULL;
        char *parts[3] = {NULL, NULL, NULL};
        char *part = strtok_r(part_copy, "#", &saveptr_part);
        int part_idx = 0;
        while (part && part_idx < 3) {
            parts[part_idx++] = part;
            part = strtok_r(NULL, "#", &saveptr_part);
        }

        /* Center point is parts[1] if 3 parts, or parts[0] if 1 part */
        char *point_str = (part_idx >= 3) ? parts[1] : parts[0];
        if (point_str) {
            char *saveptr_xy = NULL;
            char *xy_copy = strdup(point_str);
            if (xy_copy) {
                char *x_str = strtok_r(xy_copy, ";", &saveptr_xy);
                char *y_str = strtok_r(NULL, ";", &saveptr_xy);
                if (x_str && y_str) {
                    float x = (float)atof(x_str);
                    float y = (float)atof(y_str);

                    /* Set {name}_p{N}_x and {name}_p{N}_y */
                    snprintf(param_name, sizeof(param_name), "%s_p%d_x", base_name, pt_idx);
                    set_hook_float(hook, param_name, x);

                    snprintf(param_name, sizeof(param_name), "%s_p%d_y", base_name, pt_idx);
                    set_hook_float(hook, param_name, y);
                    pt_idx++;
                }
                free(xy_copy);
            }
        }
        free(part_copy);
        segment = strtok_r(NULL, "|", &saveptr_seg);
    }

    free(curve_copy);

    /* Set curve_num_points parameter */
    snprintf(param_name, sizeof(param_name), "%s_num_points", base_name);
    set_hook_float(hook, param_name, (float)pt_idx);

    return pt_idx;
}

/* Check if shader has a _num_points parameter for this base name,
 * indicating it expects curve data. */
static int is_curve_parameter(const struct pl_hook *hook, const char *base_name)
{
    char check_name[256];
    snprintf(check_name, sizeof(check_name), "%s_num_points", base_name);
    for (int i = 0; i < hook->num_parameters; i++) {
        if (strcmp(hook->parameters[i].name, check_name) == 0)
            return 1;
    }
    return 0;
}

static void apply_shader_params(mlt_filter filter,
                                mlt_frame frame,
                                mlt_properties props,
                                const struct pl_hook *hook)
{
    if (!hook || hook->num_parameters <= 0)
        return;

    mlt_position position = mlt_filter_get_position(filter, frame);
    mlt_position length = mlt_filter_get_length2(filter, frame);

    /* Reserved time parameters, filled from the frame position unless the
     * user set them (shader_param.iTime / shader_param.iFrame_f):
     *   iTime    seconds since the filter start
     *   iFrame_f frame number since the filter start (float) */
    {
        mlt_profile profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
        double fps = profile && profile->frame_rate_den > 0
                         ? (double) profile->frame_rate_num / profile->frame_rate_den
                         : 25.0;
        if (!mlt_properties_exists(props, "shader_param.iTime"))
            set_hook_float(hook, "iTime", (float) (position / fps));
        if (!mlt_properties_exists(props, "shader_param.iFrame_f"))
            set_hook_float(hook, "iFrame_f", (float) position);
    }

    int n = mlt_properties_count(props);
    for (int i = 0; i < n; i++) {
        const char *key = mlt_properties_get_name(props, i);
        if (!key || strncmp(key, "shader_param.", 13) != 0)
            continue;

        const char *param_name = key + 13; /* bare name after prefix */

        /* Hex color value (Kdenlive color picker, 0xRRGGBBaa): distribute
         * R/G/B (0-255) to shader params <name>_r, <name>_g, <name>_b. */
        const char *val_str = mlt_properties_get(props, key);
        /* Animated colour, as Kdenlive writes it after an undo or from the
         * colour picker of an animated parameter: "0=#aaRRGGBB;25=...".
         * Read the colour at this frame and pass it on as 0xRRGGBBaa. */
        const char *eq = val_str ? strchr(val_str, '=') : NULL;
        if (eq && (eq[1] == '#' || (eq[1] == '0' && (eq[2] == 'x' || eq[2] == 'X')))) {
            mlt_color c = mlt_properties_anim_get_color(props, key, position, length);
            char hex[16];
            snprintf(hex, sizeof(hex), "0x%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
            if (try_apply_color_param(hook, param_name, hex))
                continue;
        }
        if (val_str && try_apply_color_param(hook, param_name, val_str))
            continue;

        /* bezier_spline curve string: expand to <name>_num_points and
         * <name>_p<N>_x/_y when the shader declares <name>_num_points. */
        if (val_str && strchr(val_str, ';') && is_curve_parameter(hook, param_name)) {
            parse_and_expand_curve(hook, val_str, param_name);
            continue;
        }

        /* Match against the hook's exported parameters by name */
        for (int j = 0; j < hook->num_parameters; j++) {
            const struct pl_hook_par *par = &hook->parameters[j];
            if (strcmp(par->name, param_name) == 0 && par->data) {
                /* par->data is explicitly mutable (pl_var_data *) even
                 * though the hook itself is const — libplacebo documents
                 * it as "may be updated at any time by the user". */
                if (par->type == PL_VAR_FLOAT) {
                    par->data->f
                        = (float) mlt_properties_anim_get_double(props, key, position, length);
                } else if (par->type == PL_VAR_SINT) {
                    par->data->i = mlt_properties_anim_get_int(props, key, position, length);
                } else if (par->type == PL_VAR_UINT) {
                    par->data->u
                        = (unsigned) mlt_properties_anim_get_int(props, key, position, length);
                }
                break;
            }
        }
    }
}

/* Load/reload shader if needed. Returns 1 if hooks are available. */
static int ensure_shader(mlt_filter filter, shader_private *priv, pl_gpu gpu)
{
    mlt_properties props = MLT_FILTER_PROPERTIES(filter);
    const char *shader_path = mlt_properties_get(props, "shader_path");
    const char *shader_text = mlt_properties_get(props, "shader_text");

    /* Check if we need to reload from file */
    if (shader_path && *shader_path) {
        time_t mtime = file_mtime(shader_path);
        int need_reload = 0;

        if (!priv->loaded_path || strcmp(priv->loaded_path, shader_path) != 0)
            need_reload = 1;
        else if (mtime != priv->loaded_mtime)
            need_reload = 1;

        if (need_reload) {
            /* Free old shader */
            if (priv->hooks[0])
                pl_mpv_user_shader_destroy(&priv->hooks[0]);
            priv->num_hooks = 0;
            free(priv->loaded_path);
            priv->loaded_path = NULL;

            /* Read and parse */
            size_t len = 0;
            char *text = read_file(shader_path, &len);
            if (!text) {
                mlt_log_error(MLT_FILTER_SERVICE(filter),
                              "Failed to read shader file: %s\n",
                              shader_path);
                return 0;
            }

            priv->hooks[0] = pl_mpv_user_shader_parse(gpu, text, len);
            free(text);

            if (!priv->hooks[0]) {
                mlt_log_error(MLT_FILTER_SERVICE(filter),
                              "Failed to parse shader: %s\n",
                              shader_path);
                return 0;
            }

            priv->num_hooks = 1;
            priv->loaded_path = strdup(shader_path);
            priv->loaded_mtime = mtime;
            mlt_log_info(MLT_FILTER_SERVICE(filter), "Loaded shader: %s\n", shader_path);
        }
        return priv->num_hooks > 0;
    }

    /* Check inline shader_text */
    if (shader_text && *shader_text) {
        if (!priv->loaded_text || strcmp(priv->loaded_text, shader_text) != 0) {
            /* Free old shader */
            if (priv->hooks[0])
                pl_mpv_user_shader_destroy(&priv->hooks[0]);
            priv->num_hooks = 0;
            free(priv->loaded_text);
            priv->loaded_text = NULL;

            /* Decode base64-encoded shader_text (prefix "base64:") */
            const char *parse_text = shader_text;
            size_t parse_len = strlen(shader_text);
            char *decoded = NULL;
            if (strncmp(shader_text, "base64:", 7) == 0) {
                const char *b64 = shader_text + 7;
                size_t b64_len = strlen(b64);
                decoded = malloc(b64_len + 1); /* decoded is always <= input */
                if (decoded) {
                    long dec_len = b64_decode(b64, b64_len, decoded);
                    if (dec_len > 0) {
                        parse_text = decoded;
                        parse_len = (size_t) dec_len;
                    }
                }
            }

            priv->hooks[0] = pl_mpv_user_shader_parse(gpu, parse_text, parse_len);
            if (!priv->hooks[0]) {
                mlt_log_error(MLT_FILTER_SERVICE(filter), "Failed to parse inline shader_text\n");
                free(decoded);
                return 0;
            }

            priv->num_hooks = 1;
            priv->loaded_text = strdup(shader_text);
            mlt_log_info(MLT_FILTER_SERVICE(filter),
                         "Loaded inline shader (%" PRIu64 " bytes%s)\n",
                         (uint64_t) parse_len,
                         decoded ? ", base64-decoded" : "");
            free(decoded);
        }
        return priv->num_hooks > 0;
    }

    return 0; /* no shader configured */
}

static int filter_get_image(mlt_frame frame,
                            uint8_t **image,
                            mlt_image_format *format,
                            int *width,
                            int *height,
                            int writable)
{
    mlt_filter filter = mlt_frame_pop_service(frame);
    mlt_properties filter_props = MLT_FILTER_PROPERTIES(filter);

    pl_gpu gpu = placebo_gpu_get();
    pl_renderer renderer = placebo_renderer_get();
    if (!gpu || !renderer) {
        mlt_log_warning(MLT_FILTER_SERVICE(filter), "GPU not available, passing frame through\n");
        return mlt_frame_get_image(frame, image, format, width, height, writable);
    }

    /* Not all GPU backends guarantee rgba8 support (e.g. some OpenGL ES) */
    pl_fmt rgba_fmt = pl_find_named_fmt(gpu, "rgba8");
    if (!rgba_fmt) {
        mlt_log_error(MLT_FILTER_SERVICE(filter), "GPU does not support rgba8 format\n");
        return mlt_frame_get_image(frame, image, format, width, height, writable);
    }

    /* Private data allocated during init; just read it here (safe). */
    shader_private *priv = mlt_properties_get_data(filter_props, "_shader_priv", NULL);
    if (!priv)
        return mlt_frame_get_image(frame, image, format, width, height, writable);

    /* Fast path: skip the GPU pipeline entirely when no shader is configured.
     * Property reads are safe here; we only mutate priv under placebo_render_lock. */
    const char *shader_path = mlt_properties_get(filter_props, "shader_path");
    const char *shader_text = mlt_properties_get(filter_props, "shader_text");
    if ((!shader_path || !*shader_path) && (!shader_text || !*shader_text))
        return mlt_frame_get_image(frame, image, format, width, height, writable);

    /* Fetch the upstream image before acquiring the render lock so the
     * potentially-expensive upstream pipeline runs concurrently with other
     * frames that are already inside the lock. */
    placebo_frame_set_requested_tex(frame, 1);
    *format = mlt_image_private;
    int error = mlt_frame_get_image(frame, image, format, width, height, 1);
    placebo_frame_set_requested_tex(frame, 0);
    if (error || !*image)
        return error;

    mlt_log_debug(NULL, "[placebo.shader] Got image from upstream: format=%d\n", *format);

    int w = *width;
    int h = *height;

    if (!placebo_frame_is_tex(frame, *format)) {
        mlt_log_error(MLT_FILTER_SERVICE(filter),
                      "Expected placebo private input, got %s (%s)\n",
                      mlt_image_format_name(*format),
                      mlt_properties_get(MLT_FRAME_PROPERTIES(frame), MLT_PLACEBO_IMAGE_PRIVATE));
        return 1;
    }
    pl_tex src_tex = placebo_image_get_tex(*image);
    if (!src_tex)
        return 1;

    /* Hold the render lock for the entire shader-reload + render sequence.
     * Without this, concurrent worker threads can race on priv->hooks:
     * one thread destroys and replaces hooks[0] while another thread is
     * still using it in pl_render_image (use-after-free / double-destroy). */
    placebo_render_lock();

    /* Reload shader if path/text/mtime changed; returns 0 if unavailable. */
    if (!ensure_shader(filter, priv, gpu)) {
        placebo_render_unlock();
        /* src_tex is already attached to the frame; pass it through. */
        return 0;
    }

    /* sampleable is needed so a subsequent placebo filter can bind this
     * texture as its source without re-uploading from RAM. */
    pl_tex dst_tex = pl_tex_create(gpu,
                                   pl_tex_params(.w = w,
                                                 .h = h,
                                                 .format = rgba_fmt,
                                                 .sampleable = true,
                                                 .renderable = true,
                                                 .host_readable = true, ));
    if (!dst_tex) {
        mlt_log_error(MLT_FILTER_SERVICE(filter), "Failed to create dest texture\n");
        placebo_render_unlock();
        return 1;
    }

    /* Build pl_frames.
     *
     * Alpha: pl_color_repr_rgb leaves repr.alpha as PL_ALPHA_UNKNOWN, and
     * libplacebo would then target PL_ALPHA_PREMULTIPLIED. MLT expects straight
     * RGBA, so both frames are marked PL_ALPHA_INDEPENDENT. */
    struct pl_color_repr repr_rgba = pl_color_repr_rgb;
    repr_rgba.alpha = PL_ALPHA_INDEPENDENT;

    struct pl_frame pl_src = {
        .num_planes = 1,
        .planes = {{
            .texture = src_tex,
            .components = 4,
            .component_mapping = {0, 1, 2, 3},
        }},
        .repr = repr_rgba,
        .color = pl_color_space_srgb,
    };

    struct pl_frame pl_dst = {
        .num_planes = 1,
        .planes = {{
            .texture = dst_tex,
            .components = 4,
            .component_mapping = {0, 1, 2, 3},
        }},
        .repr = repr_rgba,
        .color = pl_color_space_srgb,
    };

    /* Override DYNAMIC shader parameters with values from MLT properties.
     * Must happen after textures are set up but before pl_render_image,
     * because the render call reads par->data to build the shader. */
    if (priv->num_hooks > 0 && priv->hooks[0]) {
        apply_shader_params(filter, frame, filter_props, priv->hooks[0]);
    }

    /* Render with shader hooks */
    struct pl_render_params params = pl_render_default_params;
    params.hooks = priv->hooks;
    params.num_hooks = priv->num_hooks;
    /* Without this libplacebo blends transparent pixels against opaque black
     * (PL_CLEAR_COLOR) and drops the alpha channel. */
    params.background_transparency = 1.0f;

    placebo_log_errors_reset();
    if (!pl_render_image(renderer, &pl_src, &pl_dst, &params)) {
        mlt_log_warning(MLT_FILTER_SERVICE(filter), "pl_render_image with shader hook failed\n");
    }
    /* Expose the shader error (if any) so MCP and the UI can show it. */
    {
        const char *err = placebo_log_errors_get();
        const char *prev = mlt_properties_get(filter_props, "shader_error");
        if (strcmp(err, prev ? prev : "") != 0)
            mlt_properties_set(filter_props, "shader_error", err);
    }

    placebo_render_unlock();

    *format = mlt_image_private;
    *image = (uint8_t *) dst_tex;
    if (placebo_frame_set_tex(frame, dst_tex)) {
        placebo_render_lock();
        pl_tex_destroy(gpu, &dst_tex);
        placebo_render_unlock();
        *image = NULL;
        return 1;
    }

    return 0;
}

static mlt_frame filter_process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, filter_get_image);
    mlt_frame_prepend_convert_image(frame, placebo_convert_image);
    return frame;
}

mlt_filter filter_placebo_shader_init(mlt_profile profile,
                                      mlt_service_type type,
                                      const char *id,
                                      char *arg)
{
    mlt_filter filter = mlt_filter_new();
    if (filter) {
        filter->process = filter_process;
        mlt_properties props = MLT_FILTER_PROPERTIES(filter);
        mlt_properties_set(props, "shader_path", arg ? arg : "");
        mlt_properties_set(props, "shader_text", "");
        shader_private *priv = calloc(1, sizeof(shader_private));
        if (!priv) {
            mlt_filter_close(filter);
            return NULL;
        }
        mlt_properties_set_data(props, "_shader_priv", priv, 0, shader_private_destroy, NULL);
    }
    return filter;
}
