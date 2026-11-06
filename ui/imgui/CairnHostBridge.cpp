#include "CairnHostBridge.h"

namespace cairn {

CairnHostBridge::CairnHostBridge() : bridge_(std::make_shared<CairnBridge>()) {}

CairnHostBridge::CairnHostBridge(std::shared_ptr<CairnBridge> bridge)
    : bridge_(std::move(bridge)) {}

CairnBridge& CairnHostBridge::Bridge() { return *bridge_; }
const CairnBridge& CairnHostBridge::Bridge() const { return *bridge_; }

}  // namespace cairn
