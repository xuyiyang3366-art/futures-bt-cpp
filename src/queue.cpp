#include "fbt/queue.h"
#include <algorithm>

namespace fbt {

double arrival_queue(double initial, double elapsed_ms, int reference_ms,
                     double insert_lots, double cancel_fraction) {
    if (reference_ms <= 0) return initial;
    double fraction = std::clamp(static_cast<double>(elapsed_ms) / reference_ms, 0.0, 1.0);
    double cancelled = initial * cancel_fraction * fraction;
    double inserted = insert_lots * fraction;
    return initial - cancelled + inserted;
}

double insert_ahead(double net_added, double share, double fraction) {
    return std::max(0.0, net_added) * share * fraction;
}

double cancel_ahead(double ahead, double remaining, double displayed,
                    const std::string& model, double share, double fraction) {
    if (model == "prob") {
        if (remaining <= 0.0) return ahead;
        return ahead * (1.0 - share * (1.0 - displayed / remaining) * fraction);
    }
    double target = std::min(ahead, displayed);
    return ahead + (target - ahead) * fraction;
}

}  // namespace fbt
