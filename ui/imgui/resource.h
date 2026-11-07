// resource.h - identifiers for RedSquirrel.rc.
//
// Plain include guards rather than #pragma once: this header is read by the
// Windows resource compiler as well as by the C++ compiler, and rc.exe supports
// only a subset of preprocessor directives.
//
// IDI_REDSQUIRREL is deliberately the lowest ICON id in the binary. Explorer shows the
// icon resource with the numerically lowest id as the file's icon, so a second
// icon added later with a smaller number would silently take over.
#ifndef CAIRN_RESOURCE_H
#define CAIRN_RESOURCE_H

#define IDI_REDSQUIRREL 101

#endif  // CAIRN_RESOURCE_H
