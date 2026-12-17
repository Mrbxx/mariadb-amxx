// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#pragma once

#include <mariadb_version.h>

#define MODULE_NAME     "MySQL"
#define MODULE_META     "MySQL (MariaDB)"
#define MODULE_VERSION  "0.7.3+mariadb" MARIADB_PACKAGE_VERSION
#define MODULE_AUTHOR   "Boziak."
#define MODULE_URL      "https://banly.eu"
#define MODULE_LOGTAG   "MySQL"
#define MODULE_LIBRARY  "mysql"
#define MODULE_LIBCLASS "sqlx"
#define MODULE_DATE     __DATE__

#define USE_METAMOD

#define FN_META_QUERY            OnMetaQuery
#define FN_AMXX_ATTACH           OnAmxxAttach
#define FN_AMXX_DETACH           OnAmxxDetach
#define FN_AMXX_PLUGINSLOADED    OnPluginsLoaded
#define FN_AMXX_PLUGINSUNLOADING OnPluginsUnloading
#define FN_AMXX_PLUGINSUNLOADED  OnPluginsUnloaded
#define FN_StartFrame            StartFrame
