#include "unity.h"
#include "output.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void test_e1b_output_nmea(void)
{
    pvt_solution_t sol;
    sol.x = 4396463.3; /* Geneva approx ECEF */
    sol.y = 474169.7;
    sol.z = 4581510.0;
    sol.valid = true;
    sol.pdop = 1.2;

    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);

    /* Output NMEA at roughly 12:00:00 GPS time */
    double tow = 12 * 3600; /* 43200 */
    e1b_output_nmea(&sol, tow, f);

    rewind(f);
    char buf[256];
    char *res = fgets(buf, sizeof(buf), f);
    TEST_ASSERT_NOT_NULL(res);
    
    /* Expected GPGGA format check */
    TEST_ASSERT_EQUAL_STRING_LEN("$GPGGA,120000.00,", buf, 17);
    /* Latitude should be around 4620.xxxx,N */
    TEST_ASSERT_NOT_NULL(strstr(buf, "4612.4"));
    /* Longitude should be around 00609.xxxx,E */
    TEST_ASSERT_NOT_NULL(strstr(buf, "E,1,04,1.2"));
    
    fclose(f);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_e1b_output_nmea);
    return UNITY_END();
}
