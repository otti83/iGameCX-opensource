#ifndef __WINE_IGX_CODE_FETCH_TEST_H
#define __WINE_IGX_CODE_FETCH_TEST_H

#include <stdint.h>

enum igx_code_fetch_test_unix_func
{
    unix_igx_code_fetch_query,
    unix_igx_code_fetch_copy,
    unix_igx_code_fetch_stats,
    unix_igx_code_fetch_test_func_count,
};

struct igx_code_fetch_test_stats_params
{
    uint64_t invalidations;
    uint64_t bytes;
    uint32_t api_present;
    uint32_t reserved;
};

struct igx_code_fetch_test_copy_params
{
    uint64_t guest_ea;
    uint32_t guest_bits;
    uint32_t length;
    uint32_t status;
    uint32_t query_api_present;
    uint32_t bytes_read;
    uint32_t ntstatus;
    unsigned char bytes[64];
};

struct igx_code_fetch_test_query_params
{
    uint64_t guest_ea;
    uint32_t guest_bits;
    uint32_t status;
    uint32_t query_api_present;
    uint32_t ntstatus;
};

#endif
