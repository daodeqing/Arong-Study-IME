#include "tests/includes/test_framework.h"
#include "engine/shuangpin/shuangpin_query.h"

TEST_CASE(ApplySegmentationCasesPreservesUppercaseMarkers)
{
    const std::string segmented = "xi'te'le'aa";
    const std::string cased = "xiteleaA";
    REQUIRE_EQ(shuangpin::apply_segmentation_cases(segmented, cased), std::string("xi'te'le'aA"));
}
