/*
 * factory.c -- the factory method interfaces
 * Copyright (C) 2007 Jean-Baptiste Mardelle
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

#include "mltkdenlive_export.h"
#include <framework/mlt.h>
#include <limits.h>
#include <string.h>

extern mlt_filter filter_boxblur_init(mlt_profile profile,
                                      mlt_service_type type,
                                      const char *id,
                                      char *arg);
extern mlt_filter filter_freeze_init(mlt_profile profile,
                                     mlt_service_type type,
                                     const char *id,
                                     char *arg);
extern mlt_filter filter_wave_init(mlt_profile profile,
                                   mlt_service_type type,
                                   const char *id,
                                   char *arg);
extern mlt_filter filter_posterize_time_init(mlt_profile profile,
                                             mlt_service_type type,
                                             const char *id,
                                             char *arg);
extern mlt_producer producer_framebuffer_init(mlt_profile profile,
                                              mlt_service_type type,
                                              const char *id,
                                              char *arg);
extern mlt_transition transition_displacement_map_init(mlt_profile profile,
                                                       mlt_service_type type,
                                                       const char *id,
                                                       char *arg);
extern mlt_transition transition_compound_blur_init(mlt_profile profile,
                                                    mlt_service_type type,
                                                    const char *id,
                                                    char *arg);
extern mlt_transition transition_set_matte_init(mlt_profile profile,
                                                mlt_service_type type,
                                                const char *id,
                                                char *arg);
extern mlt_transition transition_compound_arithmetic_init(mlt_profile profile,
                                                          mlt_service_type type,
                                                          const char *id,
                                                          char *arg);
extern mlt_transition transition_calculations_init(mlt_profile profile,
                                                   mlt_service_type type,
                                                   const char *id,
                                                   char *arg);
extern mlt_transition transition_difference_matte_init(mlt_profile profile,
                                                       mlt_service_type type,
                                                       const char *id,
                                                       char *arg);
extern mlt_transition transition_cc_glass_init(mlt_profile profile,
                                               mlt_service_type type,
                                               const char *id,
                                               char *arg);
extern mlt_transition transition_texturize_init(mlt_profile profile,
                                                mlt_service_type type,
                                                const char *id,
                                                char *arg);
extern mlt_transition transition_cc_image_wipe_init(mlt_profile profile,
                                                    mlt_service_type type,
                                                    const char *id,
                                                    char *arg);

static mlt_properties metadata(mlt_service_type type, const char *id, void *data)
{
    char file[PATH_MAX];
    snprintf(file, PATH_MAX, "%s/kdenlive/%s", mlt_environment("MLT_DATA"), (char *) data);
    return mlt_properties_parse_yaml(file);
}

MLTKDENLIVE_EXPORT MLT_REPOSITORY
{
    MLT_REGISTER(mlt_service_filter_type, "boxblur", filter_boxblur_init);
    MLT_REGISTER(mlt_service_filter_type, "freeze", filter_freeze_init);
    MLT_REGISTER(mlt_service_filter_type, "wave", filter_wave_init);
    MLT_REGISTER(mlt_service_filter_type, "posterize_time", filter_posterize_time_init);
    MLT_REGISTER(mlt_service_producer_type, "framebuffer", producer_framebuffer_init);
    MLT_REGISTER(mlt_service_transition_type, "displacement_map", transition_displacement_map_init);
    MLT_REGISTER(mlt_service_transition_type, "compound_blur", transition_compound_blur_init);
    MLT_REGISTER(mlt_service_transition_type, "set_matte", transition_set_matte_init);
    MLT_REGISTER(mlt_service_transition_type, "compound_arithmetic", transition_compound_arithmetic_init);
    MLT_REGISTER(mlt_service_transition_type, "calculations", transition_calculations_init);
    MLT_REGISTER(mlt_service_transition_type, "difference_matte", transition_difference_matte_init);
    MLT_REGISTER(mlt_service_transition_type, "cc_glass", transition_cc_glass_init);
    MLT_REGISTER(mlt_service_transition_type, "texturize", transition_texturize_init);
    MLT_REGISTER(mlt_service_transition_type, "cc_image_wipe", transition_cc_image_wipe_init);

    MLT_REGISTER_METADATA(mlt_service_filter_type, "boxblur", metadata, "filter_boxblur.yml");
    MLT_REGISTER_METADATA(mlt_service_filter_type, "freeze", metadata, "filter_freeze.yml");
    MLT_REGISTER_METADATA(mlt_service_filter_type, "wave", metadata, "filter_wave.yml");
    MLT_REGISTER_METADATA(mlt_service_filter_type,
                          "posterize_time",
                          metadata,
                          "filter_posterize_time.yml");
    MLT_REGISTER_METADATA(mlt_service_producer_type,
                          "framebuffer",
                          metadata,
                          "producer_framebuffer.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "displacement_map",
                          metadata,
                          "transition_displacement_map.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "compound_blur",
                          metadata,
                          "transition_compound_blur.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "set_matte",
                          metadata,
                          "transition_set_matte.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "compound_arithmetic",
                          metadata,
                          "transition_compound_arithmetic.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "calculations",
                          metadata,
                          "transition_calculations.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "difference_matte",
                          metadata,
                          "transition_difference_matte.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "cc_glass",
                          metadata,
                          "transition_cc_glass.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "texturize",
                          metadata,
                          "transition_texturize.yml");
    MLT_REGISTER_METADATA(mlt_service_transition_type,
                          "cc_image_wipe",
                          metadata,
                          "transition_cc_image_wipe.yml");
}
