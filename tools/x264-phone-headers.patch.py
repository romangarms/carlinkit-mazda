#!/usr/bin/env python3
"""Patch x264's encoder/set.c so two SPS values can be forced from the environment:
     X264_FRAME_NUM_BITS   log2_max_frame_num            (the phone uses 12; x264 would pick 4)
     X264_POC_LSB_BITS     picture-order-count type 0 with this many bits (the phone uses 13; x264 would use type 2)
   The car decodes injected slices with the PHONE's SPS, so our slice headers must use its field widths.
   Usage: x264-phone-headers.patch.py path/to/x264"""
import sys
p=sys.argv[1]+'/encoder/set.c'; s=open(p).read()
if 'X264_FRAME_NUM_BITS' in s: print('already patched'); sys.exit(0)
a='    sps->b_vui = 1;'
assert s.count(a)==1, 'x264 source layout changed: patch by hand'
s=s.replace(a,'''    {   /* carlinkit-mazda: match the phone's slice-header layout */
        const char *e = getenv( "X264_FRAME_NUM_BITS" );
        if( e && atoi( e ) >= 4 && atoi( e ) <= 16 ) sps->i_log2_max_frame_num = atoi( e );
        e = getenv( "X264_POC_LSB_BITS" );
        if( e && atoi( e ) >= 4 && atoi( e ) <= 16 ) { sps->i_poc_type = 0; sps->i_log2_max_poc_lsb = atoi( e ); }
    }
'''+a)
open(p,'w').write(s); print('patched',p)
