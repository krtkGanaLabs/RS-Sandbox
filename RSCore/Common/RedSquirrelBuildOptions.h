#pragma once

// Build switches for what needs a model or a remote provider. A placeholder for now: the real build flags come later
// and replace these defaults only (-DREDSQUIRREL_BUILD_MODELS=0 / -DREDSQUIRREL_BUILD_REMOTE=0). The one place for them:
// the capability table and `rs about` / Settings > About both include this, so they cannot disagree.
#ifndef REDSQUIRREL_BUILD_MODELS
#define REDSQUIRREL_BUILD_MODELS 1
#endif
#ifndef REDSQUIRREL_BUILD_REMOTE
#define REDSQUIRREL_BUILD_REMOTE 1
#endif
