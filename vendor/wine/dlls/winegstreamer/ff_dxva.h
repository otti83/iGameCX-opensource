#include <limits.h>
#include "ff_vt.h"

struct bits
{
    uint8_t data[6144];
    unsigned int pos;
};

static void put(struct bits *b, unsigned int n, uint32_t v)
{
    while (n--)
    {
        if (b->pos / 8 >= sizeof(b->data)) return;
        if ((v >> n) & 1) b->data[b->pos / 8] |= 0x80 >> (b->pos & 7);
        b->pos++;
    }
}

static void put_ue(struct bits *b, uint32_t v)
{
    unsigned int n = 0;
    while ((v + 1) >> (n + 1)) ++n;
    put(b, n, 0);
    put(b, n + 1, v + 1);
}

static void put_se(struct bits *b, int v)
{
    put_ue(b, v > 0 ? 2 * v - 1 : -2 * v);
}

static size_t put_nal(uint8_t *out, const uint8_t *header, unsigned int header_size, struct bits *b)
{
    size_t n = 0, i, size;
    unsigned int zeros = 0;

    put(b, 1, 1);
    while (b->pos & 7) put(b, 1, 0);
    size = b->pos / 8;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 1;
    memcpy(out + n, header, header_size);
    n += header_size;
    for (i = 0; i < size; ++i)
    {
        if (zeros >= 2 && b->data[i] <= 3)
        {
            out[n++] = 3;
            zeros = 0;
        }
        out[n++] = b->data[i];
        zeros = b->data[i] ? 0 : zeros + 1;
    }
    return n;
}

static const uint8_t *next_nal(const uint8_t *at, const uint8_t *end)
{
    for (; at + 3 < end; ++at)
        if (!at[0] && !at[1] && at[2] == 1) return at + 3;
    return NULL;
}

struct reader
{
    const uint8_t *at, *end;
    unsigned int bit, zeros;
};

static unsigned int get(struct reader *r, unsigned int n)
{
    unsigned int v = 0;

    while (n--)
    {
        if (r->at >= r->end) return v << (n + 1);
        v = (v << 1) | ((*r->at >> (7 - r->bit)) & 1);
        if (++r->bit == 8)
        {
            r->bit = 0;
            r->zeros = *r->at ? 0 : r->zeros + 1;
            ++r->at;
            if (r->zeros >= 2 && r->at < r->end && *r->at == 3)
            {
                ++r->at;
                r->zeros = 0;
            }
        }
    }
    return v;
}

static unsigned int get_ue(struct reader *r)
{
    unsigned int n = 0;
    while (n < 31 && !get(r, 1) && r->at < r->end) ++n;
    return (1u << n) - 1 + get(r, n);
}

static void h264_scaling_list(struct bits *b, const uint8_t *list, unsigned int size)
{
    int last = 8;
    unsigned int i;

    put(b, 1, 1);
    for (i = 0; i < size; ++i)
    {
        int delta = (int)list[i] - last;
        if (delta > 127) delta -= 256;
        if (delta < -128) delta += 256;
        put_se(b, delta);
        last = list[i];
    }
}

static size_t h264_parameter_sets(uint8_t *out, const DXVA_PicParams_H264 *p, const uint8_t *qm, unsigned int pps_id)
{
    static const uint8_t sps_header = 0x67, pps_header = 0x68;
    const unsigned int height = p->wFrameHeightInMbsMinus1 + 1;
    struct bits sps = {{0}}, pps = {{0}};
    unsigned int i;
    size_t n;

    if (!p->ContinuationFlag) return 0;

    put(&sps, 8, p->bit_depth_luma_minus8 || p->bit_depth_chroma_minus8 ? 110 : 100);
    put(&sps, 8, 0);
    put(&sps, 8, 52);
    put_ue(&sps, 0);
    put_ue(&sps, p->chroma_format_idc);
    if (p->chroma_format_idc == 3) put(&sps, 1, p->residual_colour_transform_flag);
    put_ue(&sps, p->bit_depth_luma_minus8);
    put_ue(&sps, p->bit_depth_chroma_minus8);
    put(&sps, 1, 0);
    put(&sps, 1, 0);
    put_ue(&sps, p->log2_max_frame_num_minus4);
    put_ue(&sps, p->pic_order_cnt_type);
    if (p->pic_order_cnt_type == 0)
        put_ue(&sps, p->log2_max_pic_order_cnt_lsb_minus4);
    else if (p->pic_order_cnt_type == 1)
    {
        put(&sps, 1, p->delta_pic_order_always_zero_flag);
        put_se(&sps, 0); put_se(&sps, 0);
        put_ue(&sps, 0);
    }
    put_ue(&sps, p->num_ref_frames);
    put(&sps, 1, 1);
    put_ue(&sps, p->wFrameWidthInMbsMinus1);
    put_ue(&sps, p->frame_mbs_only_flag ? height - 1 : height / 2 - 1);
    put(&sps, 1, p->frame_mbs_only_flag);
    if (!p->frame_mbs_only_flag) put(&sps, 1, p->MbaffFrameFlag);
    put(&sps, 1, p->direct_8x8_inference_flag);
    put(&sps, 1, 0);
    put(&sps, 1, 1);
    put(&sps, 8, 0);
    put(&sps, 1, 1);
    put(&sps, 1, 1);
    put_ue(&sps, 0); put_ue(&sps, 0); put_ue(&sps, 16); put_ue(&sps, 16);
    put_ue(&sps, 0);
    put_ue(&sps, p->num_ref_frames ? p->num_ref_frames : 1);
    n = put_nal(out, &sps_header, 1, &sps);

    put_ue(&pps, pps_id);
    put_ue(&pps, 0);
    put(&pps, 1, p->entropy_coding_mode_flag);
    put(&pps, 1, p->pic_order_present_flag);
    put_ue(&pps, 0);
    put_ue(&pps, p->num_ref_idx_l0_active_minus1);
    put_ue(&pps, p->num_ref_idx_l1_active_minus1);
    put(&pps, 1, p->weighted_pred_flag);
    put(&pps, 2, p->weighted_bipred_idc);
    put_se(&pps, p->pic_init_qp_minus26);
    put_se(&pps, p->pic_init_qs_minus26);
    put_se(&pps, p->chroma_qp_index_offset);
    put(&pps, 1, p->deblocking_filter_control_present_flag);
    put(&pps, 1, p->constrained_intra_pred_flag);
    put(&pps, 1, p->redundant_pic_cnt_present_flag);
    put(&pps, 1, p->transform_8x8_mode_flag);
    put(&pps, 1, qm != NULL);
    if (qm)
    {
        for (i = 0; i < 6; ++i) h264_scaling_list(&pps, qm + 16 * i, 16);
        if (p->transform_8x8_mode_flag)
            for (i = 0; i < 2; ++i) h264_scaling_list(&pps, qm + 96 + 64 * i, 64);
    }
    put_se(&pps, p->second_chroma_qp_index_offset);
    n += put_nal(out + n, &pps_header, 1, &pps);
    return n;
}

static int h264_pps_id(const uint8_t *data, const uint8_t *end)
{
    const uint8_t *nal = data;

    while ((nal = next_nal(nal, end)))
    {
        struct reader r = {nal + 1, end};
        if ((*nal & 0x1f) != 1 && (*nal & 0x1f) != 5) continue;
        get_ue(&r);
        get_ue(&r);
        return get_ue(&r);
    }
    return 0;
}

#pragma pack(push, 1)
struct hevc_picture
{
    uint16_t PicWidthInMinCbsY, PicHeightInMinCbsY;
    uint16_t chroma_format_idc:2, separate_colour_plane_flag:1, bit_depth_luma_minus8:3, bit_depth_chroma_minus8:3,
            log2_max_pic_order_cnt_lsb_minus4:4, NoPicReorderingFlag:1, NoBiPredFlag:1, ReservedBits1:1;
    uint8_t CurrPic;
    uint8_t sps_max_dec_pic_buffering_minus1, log2_min_luma_coding_block_size_minus3,
            log2_diff_max_min_luma_coding_block_size, log2_min_transform_block_size_minus2,
            log2_diff_max_min_transform_block_size, max_transform_hierarchy_depth_inter,
            max_transform_hierarchy_depth_intra, num_short_term_ref_pic_sets, num_long_term_ref_pics_sps,
            num_ref_idx_l0_default_active_minus1, num_ref_idx_l1_default_active_minus1;
    int8_t init_qp_minus26;
    uint8_t ucNumDeltaPocsOfRefRpsIdx;
    uint16_t wNumBitsForShortTermRPSInSlice, ReservedBits2;
    uint32_t scaling_list_enabled_flag:1, amp_enabled_flag:1, sample_adaptive_offset_enabled_flag:1, pcm_enabled_flag:1,
            pcm_sample_bit_depth_luma_minus1:4, pcm_sample_bit_depth_chroma_minus1:4,
            log2_min_pcm_luma_coding_block_size_minus3:2, log2_diff_max_min_pcm_luma_coding_block_size:2,
            pcm_loop_filter_disabled_flag:1, long_term_ref_pics_present_flag:1, sps_temporal_mvp_enabled_flag:1,
            strong_intra_smoothing_enabled_flag:1, dependent_slice_segments_enabled_flag:1, output_flag_present_flag:1,
            num_extra_slice_header_bits:3, sign_data_hiding_enabled_flag:1, cabac_init_present_flag:1, ReservedBits3:5;
    uint32_t constrained_intra_pred_flag:1, transform_skip_enabled_flag:1, cu_qp_delta_enabled_flag:1,
            pps_slice_chroma_qp_offsets_present_flag:1, weighted_pred_flag:1, weighted_bipred_flag:1,
            transquant_bypass_enabled_flag:1, tiles_enabled_flag:1, entropy_coding_sync_enabled_flag:1,
            uniform_spacing_flag:1, loop_filter_across_tiles_enabled_flag:1,
            pps_loop_filter_across_slices_enabled_flag:1, deblocking_filter_override_enabled_flag:1,
            pps_deblocking_filter_disabled_flag:1, lists_modification_present_flag:1,
            slice_segment_header_extension_present_flag:1, IrapPicFlag:1, IdrPicFlag:1, IntraPicFlag:1, ReservedBits4:13;
    int8_t pps_cb_qp_offset, pps_cr_qp_offset;
    uint8_t num_tile_columns_minus1, num_tile_rows_minus1;
    uint16_t column_width_minus1[19], row_height_minus1[21];
    uint8_t diff_cu_qp_delta_depth;
    int8_t pps_beta_offset_div2, pps_tc_offset_div2;
    uint8_t log2_parallel_merge_level_minus2;
    int32_t CurrPicOrderCntVal;
    uint8_t RefPicList[15];
    uint8_t ReservedBits5;
    int32_t PicOrderCntValList[15];
    uint8_t RefPicSetStCurrBefore[8], RefPicSetStCurrAfter[8], RefPicSetLtCurr[8];
    uint16_t ReservedBits6, ReservedBits7;
    uint32_t StatusReportFeedbackNumber;
};

struct hevc_matrices
{
    uint8_t list0[6][16], list1[6][64], list2[6][64], list3[2][64];
    uint8_t dc2[6], dc3[2];
};
#pragma pack(pop)

static void hevc_profile(struct bits *b, unsigned int ten_bit)
{
    put(b, 8, ten_bit ? 2 : 1);
    put(b, 32, ten_bit ? 0x20000000 : 0x60000000);
    put(b, 4, 0x9);
    put(b, 32, 0); put(b, 12, 0);
    put(b, 8, 186);
}

static void hevc_rps(struct bits *b, const struct hevc_picture *p)
{
    int delta[15], used[15], n = 0, i, j, previous, negative = 0, positive = 0;

    for (i = 0; i < 15; ++i)
    {
        int d = p->PicOrderCntValList[i] - p->CurrPicOrderCntVal, u = 0, at;

        if (p->RefPicList[i] == 0xff || (p->RefPicList[i] & 0x80) || !d) continue;
        for (j = 0; j < 8; ++j)
            if (p->RefPicSetStCurrBefore[j] == i || p->RefPicSetStCurrAfter[j] == i) u = 1;
        for (at = n; at && delta[at - 1] > d; --at)
        {
            delta[at] = delta[at - 1];
            used[at] = used[at - 1];
        }
        delta[at] = d;
        used[at] = u;
        ++n;
    }
    for (i = 0; i < n; ++i)
        if (delta[i] < 0) ++negative; else ++positive;
    put_ue(b, negative);
    put_ue(b, positive);
    for (i = negative - 1, previous = 0; i >= 0; previous = delta[i], --i)
    {
        put_ue(b, previous - delta[i] - 1);
        put(b, 1, used[i]);
    }
    for (i = negative, previous = 0; i < n; previous = delta[i], ++i)
    {
        put_ue(b, delta[i] - previous - 1);
        put(b, 1, used[i]);
    }
}

static void hevc_scaling_list(struct bits *b, const uint8_t *list, unsigned int count, int dc)
{
    int next = 8;
    unsigned int i;

    put(b, 1, 1);
    if (dc >= 0)
    {
        put_se(b, dc - 8);
        next = dc;
    }
    for (i = 0; i < count; ++i)
    {
        int delta = (int)list[i] - next;
        if (delta > 127) delta -= 256;
        if (delta < -128) delta += 256;
        put_se(b, delta);
        next = list[i];
    }
}

static size_t hevc_parameter_sets(uint8_t *out, const struct hevc_picture *p, const struct hevc_matrices *qm,
        unsigned int pps_id, unsigned int extra_bits)
{
    static const uint8_t vps_header[2] = {0x40, 0x01}, sps_header[2] = {0x42, 0x01}, pps_header[2] = {0x44, 0x01};
    const unsigned int ten_bit = p->bit_depth_luma_minus8 || p->bit_depth_chroma_minus8;
    const unsigned int log2_min_cb = p->log2_min_luma_coding_block_size_minus3 + 3;
    struct bits vps = {{0}}, sps = {{0}}, pps = {{0}};
    unsigned int i, j;
    size_t n;

    put(&vps, 4, 0);
    put(&vps, 2, 3);
    put(&vps, 6, 0); put(&vps, 3, 0); put(&vps, 1, 1);
    put(&vps, 16, 0xffff);
    hevc_profile(&vps, ten_bit);
    put(&vps, 1, 1);
    put_ue(&vps, p->sps_max_dec_pic_buffering_minus1); put_ue(&vps, 0); put_ue(&vps, 0);
    put(&vps, 6, 0); put_ue(&vps, 0);
    put(&vps, 2, 0);
    n = put_nal(out, vps_header, 2, &vps);

    put(&sps, 4, 0); put(&sps, 3, 0); put(&sps, 1, 1);
    hevc_profile(&sps, ten_bit);
    put_ue(&sps, 0);
    put_ue(&sps, p->chroma_format_idc);
    if (p->chroma_format_idc == 3) put(&sps, 1, p->separate_colour_plane_flag);
    put_ue(&sps, p->PicWidthInMinCbsY << log2_min_cb);
    put_ue(&sps, p->PicHeightInMinCbsY << log2_min_cb);
    put(&sps, 1, 0);
    put_ue(&sps, p->bit_depth_luma_minus8);
    put_ue(&sps, p->bit_depth_chroma_minus8);
    put_ue(&sps, p->log2_max_pic_order_cnt_lsb_minus4);
    put(&sps, 1, 1);
    put_ue(&sps, p->sps_max_dec_pic_buffering_minus1);
    put_ue(&sps, 0);
    put_ue(&sps, 0);
    put_ue(&sps, p->log2_min_luma_coding_block_size_minus3);
    put_ue(&sps, p->log2_diff_max_min_luma_coding_block_size);
    put_ue(&sps, p->log2_min_transform_block_size_minus2);
    put_ue(&sps, p->log2_diff_max_min_transform_block_size);
    put_ue(&sps, p->max_transform_hierarchy_depth_inter);
    put_ue(&sps, p->max_transform_hierarchy_depth_intra);
    put(&sps, 1, p->scaling_list_enabled_flag);
    if (p->scaling_list_enabled_flag) put(&sps, 1, 0);
    put(&sps, 1, p->amp_enabled_flag);
    put(&sps, 1, p->sample_adaptive_offset_enabled_flag);
    put(&sps, 1, p->pcm_enabled_flag);
    if (p->pcm_enabled_flag)
    {
        put(&sps, 4, p->pcm_sample_bit_depth_luma_minus1);
        put(&sps, 4, p->pcm_sample_bit_depth_chroma_minus1);
        put_ue(&sps, p->log2_min_pcm_luma_coding_block_size_minus3);
        put_ue(&sps, p->log2_diff_max_min_pcm_luma_coding_block_size);
        put(&sps, 1, p->pcm_loop_filter_disabled_flag);
    }
    put_ue(&sps, p->num_short_term_ref_pic_sets);
    for (i = 0; i < p->num_short_term_ref_pic_sets; ++i)
    {
        if (i) put(&sps, 1, 0);
        hevc_rps(&sps, p);
    }
    put(&sps, 1, p->long_term_ref_pics_present_flag);
    if (p->long_term_ref_pics_present_flag)
    {
        put_ue(&sps, p->num_long_term_ref_pics_sps);
        for (i = 0; i < p->num_long_term_ref_pics_sps; ++i)
            put(&sps, p->log2_max_pic_order_cnt_lsb_minus4 + 5, 0);
    }
    put(&sps, 1, p->sps_temporal_mvp_enabled_flag);
    put(&sps, 1, p->strong_intra_smoothing_enabled_flag);
    put(&sps, 2, 0);
    if (sps.pos / 8 >= sizeof(sps.data) - 1) return 0;
    n += put_nal(out + n, sps_header, 2, &sps);

    put_ue(&pps, pps_id);
    put_ue(&pps, 0);
    put(&pps, 1, p->dependent_slice_segments_enabled_flag);
    put(&pps, 1, p->output_flag_present_flag);
    put(&pps, 3, extra_bits);
    put(&pps, 1, p->sign_data_hiding_enabled_flag);
    put(&pps, 1, p->cabac_init_present_flag);
    put_ue(&pps, p->num_ref_idx_l0_default_active_minus1);
    put_ue(&pps, p->num_ref_idx_l1_default_active_minus1);
    put_se(&pps, p->init_qp_minus26);
    put(&pps, 1, p->constrained_intra_pred_flag);
    put(&pps, 1, p->transform_skip_enabled_flag);
    put(&pps, 1, p->cu_qp_delta_enabled_flag);
    if (p->cu_qp_delta_enabled_flag) put_ue(&pps, p->diff_cu_qp_delta_depth);
    put_se(&pps, p->pps_cb_qp_offset);
    put_se(&pps, p->pps_cr_qp_offset);
    put(&pps, 1, p->pps_slice_chroma_qp_offsets_present_flag);
    put(&pps, 1, p->weighted_pred_flag);
    put(&pps, 1, p->weighted_bipred_flag);
    put(&pps, 1, p->transquant_bypass_enabled_flag);
    put(&pps, 1, p->tiles_enabled_flag);
    put(&pps, 1, p->entropy_coding_sync_enabled_flag);
    if (p->tiles_enabled_flag)
    {
        put_ue(&pps, p->num_tile_columns_minus1);
        put_ue(&pps, p->num_tile_rows_minus1);
        put(&pps, 1, p->uniform_spacing_flag);
        if (!p->uniform_spacing_flag)
        {
            for (i = 0; i < p->num_tile_columns_minus1 && i < 19; ++i) put_ue(&pps, p->column_width_minus1[i]);
            for (i = 0; i < p->num_tile_rows_minus1 && i < 21; ++i) put_ue(&pps, p->row_height_minus1[i]);
        }
        put(&pps, 1, p->loop_filter_across_tiles_enabled_flag);
    }
    put(&pps, 1, p->pps_loop_filter_across_slices_enabled_flag);
    i = p->deblocking_filter_override_enabled_flag || p->pps_deblocking_filter_disabled_flag
            || p->pps_beta_offset_div2 || p->pps_tc_offset_div2;
    put(&pps, 1, i);
    if (i)
    {
        put(&pps, 1, p->deblocking_filter_override_enabled_flag);
        put(&pps, 1, p->pps_deblocking_filter_disabled_flag);
        if (!p->pps_deblocking_filter_disabled_flag)
        {
            put_se(&pps, p->pps_beta_offset_div2);
            put_se(&pps, p->pps_tc_offset_div2);
        }
    }
    put(&pps, 1, p->scaling_list_enabled_flag && qm);
    if (p->scaling_list_enabled_flag && qm)
    {
        for (i = 0; i < 6; ++i) hevc_scaling_list(&pps, qm->list0[i], 16, -1);
        for (i = 0; i < 6; ++i) hevc_scaling_list(&pps, qm->list1[i], 64, -1);
        for (i = 0; i < 6; ++i) hevc_scaling_list(&pps, qm->list2[i], 64, qm->dc2[i]);
        for (j = 0; j < 2; ++j) hevc_scaling_list(&pps, qm->list3[j], 64, qm->dc3[j]);
    }
    put(&pps, 1, p->lists_modification_present_flag);
    put_ue(&pps, p->log2_parallel_merge_level_minus2);
    put(&pps, 1, p->slice_segment_header_extension_present_flag);
    put(&pps, 1, 0);
    n += put_nal(out + n, pps_header, 2, &pps);
    return n;
}

static int hevc_pps_id(const uint8_t *data, const uint8_t *end)
{
    const uint8_t *nal = data;

    while ((nal = next_nal(nal, end)))
    {
        const unsigned int type = (*nal >> 1) & 0x3f;
        struct reader r = {nal + 2, end};

        if (type > 31) continue;
        get(&r, 1);
        if (type >= 16 && type <= 23) get(&r, 1);
        return get_ue(&r);
    }
    return 0;
}

struct hevc_edit
{
    unsigned int rps_at, rps_bits;
    unsigned int lt_at, lt_bits;
    unsigned int reserved_at;
};

static unsigned int get_bit(const uint8_t *data, size_t bits, unsigned int *pos)
{
    unsigned int at = (*pos)++;
    return at < bits ? (data[at / 8] >> (7 - (at & 7))) & 1 : 0;
}

static uint32_t get_bits_at(const uint8_t *data, size_t bits, unsigned int *pos, unsigned int n)
{
    uint32_t v = 0;
    while (n--) v = (v << 1) | get_bit(data, bits, pos);
    return v;
}

static uint32_t get_ue_at(const uint8_t *data, size_t bits, unsigned int *pos)
{
    unsigned int n = 0;
    while (n < 31 && *pos < bits && !get_bit(data, bits, pos)) ++n;
    return (1u << n) - 1 + get_bits_at(data, bits, pos, n);
}

static unsigned int ceil_log2(unsigned int v)
{
    unsigned int n = 0;
    while ((1u << n) < v) ++n;
    return n;
}

static void hevc_parse_slice(const uint8_t *nal, size_t size, const struct hevc_picture *p, struct hevc_edit *edit)
{
    const unsigned int type = (nal[0] >> 1) & 0x3f, lsb_bits = p->log2_max_pic_order_cnt_lsb_minus4 + 4;
    const unsigned int log2_min_cb = p->log2_min_luma_coding_block_size_minus3 + 3;
    const unsigned int log2_ctb = log2_min_cb + p->log2_diff_max_min_luma_coding_block_size;
    const size_t bits = size * 8;
    unsigned int pos = 16, first, sets = p->num_short_term_ref_pic_sets, own, count, i, sps_count = 0;

    memset(edit, 0, sizeof(*edit));
    first = get_bit(nal, bits, &pos);
    if (type >= 16 && type <= 23) get_bit(nal, bits, &pos);
    get_ue_at(nal, bits, &pos);
    if (!first)
    {
        const unsigned int w = ((p->PicWidthInMinCbsY << log2_min_cb) + (1u << log2_ctb) - 1) >> log2_ctb;
        const unsigned int h = ((p->PicHeightInMinCbsY << log2_min_cb) + (1u << log2_ctb) - 1) >> log2_ctb;
        const unsigned int dependent = p->dependent_slice_segments_enabled_flag ? get_bit(nal, bits, &pos) : 0;

        get_bits_at(nal, bits, &pos, ceil_log2(w * h));
        if (dependent) return;
    }
    edit->reserved_at = pos;
    pos += p->num_extra_slice_header_bits;
    get_ue_at(nal, bits, &pos);
    if (p->output_flag_present_flag) get_bit(nal, bits, &pos);
    if (p->chroma_format_idc == 3 && p->separate_colour_plane_flag) get_bits_at(nal, bits, &pos, 2);
    if (type == 19 || type == 20) return;
    get_bits_at(nal, bits, &pos, lsb_bits);
    edit->rps_at = pos;
    own = !get_bit(nal, bits, &pos);
    if (own)
    {
        if (!p->wNumBitsForShortTermRPSInSlice) return;
        pos += p->wNumBitsForShortTermRPSInSlice;
        if (sets) edit->rps_bits = pos - edit->rps_at;
    }
    else if (sets > 1) get_bits_at(nal, bits, &pos, ceil_log2(sets));
    if (!p->long_term_ref_pics_present_flag) return;
    edit->lt_at = pos;
    if (p->num_long_term_ref_pics_sps) sps_count = get_ue_at(nal, bits, &pos);
    count = sps_count + get_ue_at(nal, bits, &pos);
    for (i = 0; i < count && i < 32 && pos < bits; ++i)
    {
        if (i < sps_count)
        {
            if (p->num_long_term_ref_pics_sps > 1) get_bits_at(nal, bits, &pos, ceil_log2(p->num_long_term_ref_pics_sps));
        }
        else get_bits_at(nal, bits, &pos, lsb_bits + 1);
        if (get_bit(nal, bits, &pos)) get_ue_at(nal, bits, &pos);
    }
    edit->lt_bits = pos - edit->lt_at;
}

static int hevc_long_term(struct bits *b, const struct hevc_picture *p)
{
    const unsigned int lsb_bits = p->log2_max_pic_order_cnt_lsb_minus4 + 4, max_lsb = 1u << lsb_bits;
    const int current_msb = p->CurrPicOrderCntVal - (p->CurrPicOrderCntVal & (max_lsb - 1));
    int order[15], used[15], n = 0, i, j, cycle = 0;

    for (j = 0; j < 8; ++j)
    {
        i = p->RefPicSetLtCurr[j];
        if (i >= 15 || p->RefPicList[i] == 0xff) continue;
        order[n] = i;
        used[n++] = 1;
    }
    for (i = 0; i < 15; ++i)
    {
        if (p->RefPicList[i] == 0xff || !(p->RefPicList[i] & 0x80)) continue;
        for (j = 0; j < n; ++j) if (order[j] == i) break;
        if (j < n) continue;
        if (n == 15) break;
        order[n] = i;
        used[n++] = 0;
    }
    if (p->num_long_term_ref_pics_sps) put_ue(b, 0);
    put_ue(b, n);
    for (i = 0; i < n; ++i)
    {
        const int poc = p->PicOrderCntValList[order[i]];
        int same = 0;

        for (j = 0; j < 15; ++j)
            if (j != order[i] && p->RefPicList[j] != 0xff && !((p->PicOrderCntValList[j] ^ poc) & (max_lsb - 1))) same = 1;
        put(b, lsb_bits, poc & (max_lsb - 1));
        put(b, 1, used[i]);
        put(b, 1, same);
        if (same)
        {
            const int wanted = (current_msb - (poc - (int)(poc & (max_lsb - 1)))) / (int)max_lsb;

            if (wanted < cycle) return 0;
            put_ue(b, wanted - cycle);
            cycle = wanted;
        }
    }
    return 1;
}

static int hevc_new_fields(const struct hevc_picture *p, const struct hevc_edit *edit, struct bits *rps, struct bits *lt)
{
    memset(rps, 0, sizeof(*rps));
    memset(lt, 0, sizeof(*lt));
    if (edit->rps_bits)
    {
        put(rps, 1, 0);
        put(rps, 1, 0);
        hevc_rps(rps, p);
    }
    if (edit->lt_bits && !hevc_long_term(lt, p)) return INT_MIN;
    return (int)rps->pos - (int)edit->rps_bits + (int)lt->pos - (int)edit->lt_bits;
}

static size_t unescape(uint8_t *out, const uint8_t *nal, size_t size)
{
    size_t i, n = 0;
    unsigned int zeros = 0;

    for (i = 0; i < size; ++i)
    {
        if (zeros >= 2 && nal[i] == 3)
        {
            zeros = 0;
            continue;
        }
        zeros = nal[i] ? 0 : zeros + 1;
        out[n++] = nal[i];
    }
    return n;
}

static size_t escape(uint8_t *out, const uint8_t *data, size_t size)
{
    size_t i, n = 0;
    unsigned int zeros = 0;

    for (i = 0; i < size; ++i)
    {
        if (zeros >= 2 && data[i] <= 3)
        {
            out[n++] = 3;
            zeros = 0;
        }
        zeros = data[i] ? 0 : zeros + 1;
        out[n++] = data[i];
    }
    return n;
}

static void copy_bits(uint8_t *out, unsigned int *to, const uint8_t *data, unsigned int from, unsigned int end)
{
    for (; from < end; ++from, ++*to)
        if ((data[from / 8] >> (7 - (from & 7))) & 1) out[*to / 8] |= 0x80 >> (*to & 7);
}

static size_t hevc_write_slice(uint8_t *out, const uint8_t *nal, size_t size, const struct hevc_picture *p,
        const struct hevc_edit *edit, const struct bits *rps, const struct bits *lt, unsigned int extra)
{
    const unsigned int reserved_end = edit->reserved_at + p->num_extra_slice_header_bits;
    unsigned int to = 0, from, rps_at = edit->rps_bits ? edit->rps_at : 0, lt_at = edit->lt_bits ? edit->lt_at : 0;
    size_t rest;

    memset(out, 0, size + 512);
    copy_bits(out, &to, nal, 0, edit->reserved_at);
    to += extra;
    from = reserved_end;
    if (rps_at)
    {
        copy_bits(out, &to, nal, from, rps_at);
        copy_bits(out, &to, rps->data, 0, rps->pos);
        from = rps_at + edit->rps_bits;
    }
    if (lt_at)
    {
        copy_bits(out, &to, nal, from, lt_at);
        copy_bits(out, &to, lt->data, 0, lt->pos);
        from = lt_at + edit->lt_bits;
    }
    if ((from & 7) != (to & 7)) return 0;
    if (from & 7)
    {
        copy_bits(out, &to, nal, from, (from + 7) & ~7u);
        from = (from + 7) & ~7u;
    }
    rest = size - from / 8;
    memcpy(out + to / 8, nal + from / 8, rest);
    return to / 8 + rest;
}

static unsigned int hevc_extra_bits(const uint8_t *data, size_t size, const struct hevc_picture *p)
{
    const uint8_t *end = data + size, *nal = next_nal(data, end), *next;
    struct hevc_edit edit;
    struct bits rps, lt;
    uint8_t head[256];
    int grown;

    for (; nal; nal = next)
    {
        size_t length;

        next = next_nal(nal, end);
        length = (next ? next - 3 : end) - nal;
        if (length < 3 || ((*nal >> 1) & 0x3f) > 31) continue;
        length = unescape(head, nal, length < sizeof(head) ? length : sizeof(head));
        hevc_parse_slice(head, length, p, &edit);
        if (!edit.reserved_at || (!edit.rps_bits && !edit.lt_bits)) continue;
        if ((grown = hevc_new_fields(p, &edit, &rps, &lt)) == INT_MIN) break;
        return (p->num_extra_slice_header_bits - grown) & 7;
    }
    return p->num_extra_slice_header_bits;
}

struct dxva_decoder
{
    struct igx_vt *vt;
    uint32_t codec;
    uint8_t *data;
    size_t capacity;
    AVCodecContext *software;
    AVPacket *packet;
    AVFrame *frame;
    AVFrame *current;
};

static void dxva_free(struct dxva_decoder *d)
{
    if (!d) return;
    igx_vt_destroy(d->vt);
    avcodec_free_context(&d->software);
    av_packet_free(&d->packet);
    av_frame_free(&d->frame);
    av_frame_free(&d->current);
    free(d->data);
    free(d);
}

static NTSTATUS wg_dxva_open(void *args)
{
    struct wg_dxva_open_params *params = args;
    struct dxva_decoder *d = calloc(1, sizeof(*d));

    params->handle = 0;
    if (!d || !(d->vt = igx_vt_create()))
    {
        dxva_free(d);
        return STATUS_NO_MEMORY;
    }
    d->codec = params->codec;
    params->handle = (UINT_PTR)d;
    return STATUS_SUCCESS;
}

static size_t dxva_lengths(uint8_t *out, const uint8_t *data, size_t size, const struct hevc_picture *hevc,
        unsigned int extra, uint8_t *scratch)
{
    const uint8_t *end = data + size, *nal = next_nal(data, end), *next;
    size_t n = 0, length;

    while (nal)
    {
        next = next_nal(nal, end);
        length = (next ? next - 3 : end) - nal;
        while (length && !nal[length - 1]) --length;
        if (length)
        {
            size_t written = length;

            if (hevc && length > 2 && ((*nal >> 1) & 0x3f) <= 31)
            {
                struct hevc_edit edit;
                struct bits rps, lt;
                const size_t raw = unescape(scratch, nal, length);
                int grown = 0;

                hevc_parse_slice(scratch, raw, hevc, &edit);
                if (edit.reserved_at && (edit.rps_bits || edit.lt_bits || extra != hevc->num_extra_slice_header_bits))
                {
                    if ((grown = hevc_new_fields(hevc, &edit, &rps, &lt)) == INT_MIN) return 0;
                    if ((grown + (int)extra - (int)hevc->num_extra_slice_header_bits) & 7) return 0;
                    written = hevc_write_slice(scratch + size + 512, scratch, raw, hevc, &edit, &rps, &lt, extra);
                    if (!written) return 0;
                    written = escape(out + n + 4, scratch + size + 512, written);
                }
                else memcpy(out + n + 4, nal, length);
            }
            else memcpy(out + n + 4, nal, length);
            out[n] = written >> 24; out[n + 1] = written >> 16; out[n + 2] = written >> 8; out[n + 3] = written;
            n += 4 + written;
        }
        nal = next;
    }
    return n;
}

static int dxva_get_buffer(AVCodecContext *context, AVFrame *frame, int flags)
{
    struct dxva_decoder *d = context->opaque;
    int ret = avcodec_default_get_buffer2(context, frame, flags);

    if (ret < 0) return ret;
    av_frame_unref(d->current);
    return av_frame_ref(d->current, frame);
}

static int dxva_software(struct dxva_decoder *d, const uint8_t *headers, size_t headers_size, const uint8_t *data,
        size_t size, uint8_t *luma, uint8_t *chroma, size_t pitch, unsigned int width, unsigned int height)
{
    unsigned int x, y, w, h;
    const AVFrame *picture;
    int ret;

    if (!d->software)
    {
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);

        if (!d->packet && !(d->packet = av_packet_alloc())) return -1;
        if (!d->frame && !(d->frame = av_frame_alloc())) return -1;
        if (!d->current && !(d->current = av_frame_alloc())) return -1;
        if (!codec || !(d->software = avcodec_alloc_context3(codec))) return -1;
        d->software->thread_count = 1;
        d->software->opaque = d;
        d->software->get_buffer2 = dxva_get_buffer;
        d->software->flags |= AV_CODEC_FLAG_OUTPUT_CORRUPT;
        d->software->flags2 |= AV_CODEC_FLAG2_SHOW_ALL;
        if (avcodec_open2(d->software, codec, NULL) < 0)
        {
            avcodec_free_context(&d->software);
            return -1;
        }
    }
    if (av_new_packet(d->packet, headers_size + size) < 0) return -1;
    memcpy(d->packet->data, headers, headers_size);
    memcpy(d->packet->data + headers_size, data, size);
    ret = avcodec_send_packet(d->software, d->packet);
    av_packet_unref(d->packet);
    if (ret < 0) return ret;
    while (!avcodec_receive_frame(d->software, d->frame)) av_frame_unref(d->frame);
    picture = d->current;
    if (!picture->data[0]
            || (picture->format != AV_PIX_FMT_YUV420P && picture->format != AV_PIX_FMT_YUVJ420P)) return -1;
    w = picture->width < width ? picture->width : width;
    h = picture->height < height ? picture->height : height;
    for (y = 0; y < h; ++y)
        memcpy(luma + y * pitch, picture->data[0] + y * picture->linesize[0], w);
    for (y = 0; y < h / 2; ++y)
    {
        const uint8_t *u = picture->data[1] + y * picture->linesize[1], *v = picture->data[2] + y * picture->linesize[2];
        uint8_t *out = chroma + y * pitch;

        for (x = 0; x < w / 2; ++x)
        {
            out[2 * x] = u[x];
            out[2 * x + 1] = v[x];
        }
    }
    return 1;
}

static NTSTATUS wg_dxva_decode(void *args)
{
    struct wg_dxva_decode_params *params = args;
    struct dxva_decoder *d = (struct dxva_decoder *)(UINT_PTR)params->handle;
    const uint8_t *data = client_data(params->data), *qm = NULL, *sets[3], *at, *next;
    size_t size = 0, set_sizes[3], length, need;
    uint8_t headers[16384], *output = (uint8_t *)client_data(params->output);
    const struct hevc_picture *hevc = NULL;
    unsigned int extra = 0;
    uint8_t *scratch = NULL;
    int count = 0, ret;

    params->got = 0;
    if (params->matrices) qm = client_data(params->matrices);
    if (d->codec == WG_DXVA_H264)
    {
        if (params->picture_size < offsetof(DXVA_PicParams_H264, SliceGroupMap)) return STATUS_INVALID_PARAMETER;
        if (qm && params->matrices_size < 224) qm = NULL;
        size = h264_parameter_sets(headers, (const DXVA_PicParams_H264 *)client_data(params->picture), qm,
                h264_pps_id(data, data + params->data_size));
    }
    else
    {
        if (params->picture_size < sizeof(struct hevc_picture)) return STATUS_INVALID_PARAMETER;
        if (qm && params->matrices_size < sizeof(struct hevc_matrices)) qm = NULL;
        hevc = (const struct hevc_picture *)client_data(params->picture);
        extra = hevc_extra_bits(data, params->data_size, hevc);
        size = hevc_parameter_sets(headers, hevc, (const struct hevc_matrices *)qm,
                hevc_pps_id(data, data + params->data_size), extra);
    }
    if (!size) return STATUS_INVALID_PARAMETER;
    if (d->codec == WG_DXVA_H264
            && !((const DXVA_PicParams_H264 *)client_data(params->picture))->frame_mbs_only_flag)
    {
        ret = dxva_software(d, headers, size, data, params->data_size, output,
                output + (size_t)params->pitch * params->height, params->pitch, params->width, params->height);
        if (ret < 0)
        {
            say("DXVA: an interlaced picture could not be decoded (%d)\n", ret);
            return STATUS_UNSUCCESSFUL;
        }
        params->got = ret;
        return STATUS_SUCCESS;
    }
    for (at = next_nal(headers, headers + size); at && count < 3; at = next, ++count)
    {
        next = next_nal(at, headers + size);
        length = (next ? next - 4 : headers + size) - at;
        sets[count] = at;
        set_sizes[count] = length;
    }
    need = (size_t)params->data_size * 2 + 65536;
    if (need > d->capacity)
    {
        uint8_t *grown = realloc(d->data, need);
        if (!grown) return STATUS_NO_MEMORY;
        d->data = grown;
        d->capacity = need;
    }
    if (hevc && !(scratch = malloc((size_t)params->data_size * 2 + 2048))) return STATUS_NO_MEMORY;
    length = dxva_lengths(d->data, data, params->data_size, hevc, extra, scratch);
    free(scratch);
    if (!length) return STATUS_INVALID_PARAMETER;
    ret = igx_vt_decode(d->vt, d->codec == WG_DXVA_HEVC, params->ten_bit, sets, set_sizes, count, d->data, length,
            output, output + (size_t)params->pitch * params->height, params->pitch, params->width, params->height);
    if (ret < 0)
    {
        say("DXVA: VideoToolbox refused a picture (%d)\n", ret);
        return STATUS_UNSUCCESSFUL;
    }
    params->got = ret;
    return STATUS_SUCCESS;
}

static NTSTATUS wg_dxva_close(void *args)
{
    struct wg_dxva_close_params *params = args;
    dxva_free((struct dxva_decoder *)(UINT_PTR)params->handle);
    return STATUS_SUCCESS;
}
