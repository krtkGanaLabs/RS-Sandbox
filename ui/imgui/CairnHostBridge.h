#pragma once

#include <memory>
#include <string>

#include "CairnBridge.h"

namespace cairn {

class CairnHostBridge {
public:
    CairnHostBridge();
    explicit CairnHostBridge(std::shared_ptr<CairnBridge> bridge);

    CairnBridge& Bridge();
    const CairnBridge& Bridge() const;

private:
    std::shared_ptr<CairnBridge> bridge_;
};

}  // namespace cairn
