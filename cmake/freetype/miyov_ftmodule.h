/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * FreeType module list for miyov-text: scalable OpenType fonts only
 * (TrueType and CFF outlines, embedded bitmaps, COLR color glyphs).
 */
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
