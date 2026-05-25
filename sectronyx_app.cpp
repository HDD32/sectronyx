// sectronyx_app.cpp
// Central application translation unit.
//
// Ordered implementation headers keep the build simple while the modules remain internally scoped.

#include "sectronyx_modules/sectronyx_core.h"
#include "sectronyx_modules/sectronyx_disk_inventory.h"
#include "sectronyx_modules/sectronyx_system_io.h"
#include "sectronyx_modules/sectronyx_gpt_repair.h"
#include "sectronyx_modules/sectronyx_restore_target.h"
#include "sectronyx_modules/sectronyx_sbix.h"
#include "sectronyx_modules/sectronyx_partition_resize.h"
#include "sectronyx_modules/sectronyx_menu.h"
#include "sectronyx_modules/sectronyx_cli.h"
