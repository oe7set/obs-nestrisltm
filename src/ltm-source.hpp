// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <obs-data.h>

struct CatalogItem;

// The source type "NestrisLTM" (Sources -> +).
constexpr const char *LTM_SOURCE_ID = "nestrisltm_source";

void registerLtmSource();
// The catalogue or the address changed: every NestrisLTM source looks again.
void refreshLtmSources();
// Settings of a source that shows this item.
void fillSourceSettings(obs_data_t *settings, const CatalogItem &item);
