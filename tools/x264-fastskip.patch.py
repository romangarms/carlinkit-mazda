#!/usr/bin/env python3
"""Patch x264's encoder/encoder.c (and common/common.h) with a fast path for unchanged macroblocks.

   gauge flags every 16x16 block it did not change as X264_MBINFO_CONSTANT. Stock x264 still walks each of the
   2400 blocks through the full machinery (load the neighbour caches, copy the source pixels in, start an analysis,
   motion-compensate, save the caches) just to decide "skip": ~31 ms a frame on the dongle when nothing changed
   (profiled 2026-12-15). The fast path takes a flagged block straight to the decision stock x264 reaches for it,
   P_SKIP with motion vector 0, when that outcome is certain: the left or top neighbour is missing or has reference 0
   and motion vector 0 (the rule that makes the skip vector 0), and the reference block's quantizer is no coarser.
   It writes what the normal path would leave behind: the skip flag, the per-block arrays later blocks read, the
   reconstructed pixels (a copy of the reference; one copy per run of such blocks in a row), the row-above backup
   and the left column used for intra prediction. The first block of each row goes the normal way, because
   mb_analyse_init sets the row's vertical motion vector limits there; so does anything else.

   The bitstream is byte for byte the same as without the fast path: `gauge -demo -o f.h264 -fastcheck` encodes
   every frame both ways and compares (all screens, 2026-12-15). X264_FASTSKIP=0 in the environment when an encoder
   is opened turns it off for that encoder.
   Usage: x264-fastskip.patch.py path/to/x264"""
import sys
root=sys.argv[1]

p=root+'/common/common.h'; s=open(p).read()
if 'carlinkit_fastskip' not in s:
    a='    x264_lookahead_t *lookahead;\n'
    assert s.count(a)==1, 'x264 source layout changed (common.h): patch by hand'
    s=s.replace(a,a+'    int carlinkit_fastskip;   /* carlinkit-mazda: fast path for unchanged blocks (tools/x264-fastskip.patch.py) */\n')
    open(p,'w').write(s); print('patched',p)

p=root+'/encoder/encoder.c'; s=open(p).read()
if 'carlinkit_fastskip' in s: print('already patched',p); sys.exit(0)

a='''    /* Create a copy of param */
    memcpy( &h->param, param, sizeof(x264_param_t) );
'''
assert s.count(a)==1, 'x264 source layout changed (encoder_open): patch by hand'
s=s.replace(a,a+'''    {   /* carlinkit-mazda: X264_FASTSKIP=0 turns the unchanged-block fast path off */
        const char *e = getenv( "X264_FASTSKIP" );
        h->carlinkit_fastskip = !e || atoi( e ) != 0;
    }
''')

a='static intptr_t slice_write( x264_t *h )\n'
assert s.count(a)==1, 'x264 source layout changed (slice_write): patch by hand'
s=s.replace(a,'''/* carlinkit-mazda: blocks x0..x1-1 of row y were skipped by the fast path. Their pixels are the reference's: copy
 * them into the new frame, keep their bottom row for the next row's intra prediction (macroblock_backup_intra) and
 * put the last one's right column where the next block copies its left one from (x264_copy_column8 in cache_load). */
static void carlinkit_skip_run( x264_t *h, int y, int x0, int x1 )
{
    int n = 16*(x1 - x0);
    int sy = h->fdec->i_stride[0], suv = h->fdec->i_stride[1];
    int ry = h->fref[0][0]->i_stride[0], ruv = h->fref[0][0]->i_stride[1];
    pixel *ty = h->fref[0][0]->plane[0] + 16*x0 + 16*y*ry, *tuv = h->fref[0][0]->plane[1] + 16*x0 + 8*y*ruv;
    h->mc.plane_copy( h->fdec->plane[0] + 16*x0 + 16*y*sy, sy, ty, ry, n, 16 );
    h->mc.plane_copy( h->fdec->plane[1] + 16*x0 + 8*y*suv, suv, tuv, ruv, n, 8 );
    memcpy( &h->intra_border_backup[y&1][0][x0*16], ty + 15*ry, n*SIZEOF_PIXEL );
    pixel *c = tuv + 7*ruv, *bk = &h->intra_border_backup[y&1][1][x0*16];
    for( int x = 0; x < x1 - x0; x++, c += 16, bk += 16 )
        for( int k = 0; k < 8; k++ ) { bk[k] = c[2*k]; bk[8+k] = c[2*k+1]; }
    pixel *ly = ty + n - 1, *luv = tuv + n - 2;
    for( int r = 0; r < 16; r++ ) h->mb.pic.p_fdec[0][15 + r*FDEC_STRIDE] = ly[r*ry];
    for( int r = 0; r < 8; r++ )
    {
        h->mb.pic.p_fdec[1][7 + r*FDEC_STRIDE] = luv[r*ruv];
        h->mb.pic.p_fdec[2][7 + r*FDEC_STRIDE] = luv[r*ruv + 1];
    }
}

'''+a)

# once per slice: may the fast path be used at all
a='''    i_mb_y = h->sh.i_first_mb / h->mb.i_mb_width;
    i_mb_x = h->sh.i_first_mb % h->mb.i_mb_width;
    i_skip = 0;
'''
assert s.count(a)==1, 'x264 source layout changed (slice_write prologue): patch by hand'
s=s.replace(a,a+'''    /* carlinkit-mazda: the conditions under which stock x264 turns a CONSTANT block into P_SKIP without looking
     * (macroblock_analyse), plus everything the fast path below does not reproduce: one thread, progressive 4:2:0,
     * CABAC, no deblocking, no slice size limit, no VBV, no AQ, no intra refresh, no weighted prediction, no stats */
    int fast_ok = h->carlinkit_fastskip && h->sh.i_type == SLICE_TYPE_P && h->fdec->mb_info && h->param.analyse.b_mb_info
               && !h->param.analyse.b_mb_info_update && h->param.b_cabac && !PARAM_INTERLACED && !SLICE_MBAFF
               && CHROMA_FORMAT == CHROMA_420 && !b_deblock && !slice_max_size && !h->param.rc.i_vbv_buffer_size
               && !h->param.rc.i_aq_mode && !h->param.b_intra_refresh && !h->sh.b_weighted_pred && !h->sh.weight[0][0].weightfn
               && !h->sh.weight[0][1].weightfn && !h->sh.weight[0][2].weightfn && !h->param.b_constrained_intra
               && h->i_thread_frames == 1 && h->param.i_log_level < X264_LOG_INFO && !h->param.rc.b_stat_write
               && (h->fdec->i_frame - h->fref[0][0]->i_frame) == 1 && h->mb.pic.i_fref[0] >= 1;
    int fast_run = -1;   /* first block of the current run of fast-path blocks in this row, or -1 */
''')

# per macroblock: right before the caches are loaded
a='''        /* load cache */
        if( SLICE_MBAFF )
            x264_macroblock_cache_load_interlaced( h, i_mb_x, i_mb_y );
'''
assert s.count(a)==1, 'x264 source layout changed (slice_write loop): patch by hand'
s=s.replace(a,'''        /* carlinkit-mazda: not the first block of a row (see the top of tools/x264-fastskip.patch.py) */
        if( fast_ok && i_mb_x > 0 && !h->mb.b_reencode_mb && (h->fdec->mb_info[mb_xy] & X264_MBINFO_CONSTANT) )
        {
            const int s8 = h->mb.i_b8_stride, s4 = h->mb.i_b4_stride;
            const int b8 = 2*(i_mb_y * s8 + i_mb_x), b4 = 4*(i_mb_y * s4 + i_mb_x);
            const int left = mb_xy - 1, top = mb_xy - h->mb.i_mb_stride;
            h->mb.i_mb_x = i_mb_x; h->mb.i_mb_y = i_mb_y; h->mb.i_mb_xy = mb_xy; h->mb.i_b8_xy = b8; h->mb.i_b4_xy = b4;
            int qp = x264_ratecontrol_mb_qp( h );
            int avt = i_mb_y != h->i_threadslice_start && top >= 0 && h->mb.slice_table[top] == h->sh.i_first_mb;
            int avl = h->mb.slice_table[left] == h->sh.i_first_mb;
            /* x264_mb_predict_mv_pskip gives 0 when A or B is missing or has ref 0 and mv 0 (an intra one has ref -1) */
            int mv0 = !avl || !avt || (h->mb.ref[0][b8-1] == 0 && !M32( h->mb.mv[0][b4-1] ))
                                   || (h->mb.ref[0][b8-s8] == 0 && !M32( h->mb.mv[0][b4-s4] ));
            if( mv0 && h->fref[0][0]->effective_qp[mb_xy] <= qp )
            {
                h->fdec->effective_qp[mb_xy] = qp;
                /* the bitstream: the skip flag, its context from the neighbours as cache_load computes it */
                if( mb_xy > h->sh.i_first_mb )
                    x264_cabac_encode_terminal( &h->cabac );
                h->mb.cache.i_neighbour_skip = (avl && !IS_SKIP( h->mb.type[left] )) + (avt && !IS_SKIP( h->mb.type[top] ));
                x264_cabac_mb_skip( h, 1 );
                /* what macroblock_cache_save stores for a P_SKIP block with mv 0 and no coefficients */
                h->mb.i_type = P_SKIP; h->mb.i_partition = D_16x16;
                h->mb.type[mb_xy] = P_SKIP;
                h->mb.slice_table[mb_xy] = h->sh.i_first_mb;
                h->mb.partition[mb_xy] = D_16x16;
                h->mb.i_mb_prev_xy = mb_xy;
                M64( h->mb.intra4x4_pred_mode[mb_xy] ) = I_PRED_4x4_DC * 0x0101010101010101ULL;
                h->mb.i_qp = h->mb.i_last_qp;
                h->mb.qp[mb_xy] = h->mb.i_qp;
                h->mb.i_last_dqp = 0;
                uint8_t *nnz = h->mb.non_zero_count[mb_xy];
                M32( &nnz[ 0] ) = 0; M32( &nnz[ 4] ) = 0; M32( &nnz[ 8] ) = 0; M32( &nnz[12] ) = 0;
                M32( &nnz[16] ) = 0; M32( &nnz[20] ) = 0; M32( &nnz[32] ) = 0; M32( &nnz[36] ) = 0;
                h->mb.i_cbp_luma = h->mb.i_cbp_chroma = 0;
                h->mb.cbp[mb_xy] = 0;
                h->mb.b_transform_8x8 = 0;
                h->mb.mb_transform_size[mb_xy] = 0;
                h->mb.ref[0][b8] = h->mb.ref[0][b8+1] = h->mb.ref[0][b8+s8] = h->mb.ref[0][b8+s8+1] = 0;
                for( int r = 0; r < 4; r++ )
                    M128( &h->mb.mv[0][b4 + r*s4] ) = M128_ZERO;
                for( int i = 0; i < h->mb.pic.i_fref[0]; i++ )
                    M32( h->mb.mvr[0][i][mb_xy] ) = 0;
                h->mb.chroma_pred_mode[mb_xy] = I_PRED_CHROMA_DC;
                M128( h->mb.mvd[0][mb_xy] ) = M128_ZERO;
                int mb_size = bs_pos(&h->out.bs) + x264_cabac_pos(&h->cabac) - mb_spos;
                x264_ratecontrol_mb( h, mb_size );   /* without VBV it only counts */
                h->stat.frame.i_mb_count[P_SKIP]++;
                if( fast_run < 0 )
                    fast_run = i_mb_x;
                if( mb_xy == h->sh.i_last_mb || i_mb_x + 1 == h->mb.i_mb_width )
                {
                    carlinkit_skip_run( h, i_mb_y, fast_run, i_mb_x + 1 );
                    fast_run = -1;
                }
                if( mb_xy == h->sh.i_last_mb )
                    break;
                if( ++i_mb_x == h->mb.i_mb_width )
                {
                    i_mb_y++;
                    i_mb_x = 0;
                }
                continue;
            }
        }
        if( fast_run >= 0 )
        {
            carlinkit_skip_run( h, i_mb_y, fast_run, i_mb_x );
            fast_run = -1;
        }

'''+a)
open(p,'w').write(s); print('patched',p)
