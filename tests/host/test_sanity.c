#include <stdint.h>
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_host_toolchain_types(void)
{
    TEST_ASSERT_EQUAL_UINT32(4U, (uint32_t)sizeof(uint32_t));
    TEST_ASSERT_EQUAL_UINT32(8U, (uint32_t)sizeof(uint64_t));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_host_toolchain_types);
    return UNITY_END();
}
