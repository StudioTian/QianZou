#pragma once

namespace qianzou {
struct StressTiming {
    bool sharedRunner = false;
    bool within(double wall, double cpu, double limit, double wallBackstop) const {
        return wall <= limit || (sharedRunner && cpu <= limit && wall <= wallBackstop);
    }
};
}
