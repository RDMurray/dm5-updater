#ifndef DM5_OPUS_OGG_PREFIX_H
#define DM5_OPUS_OGG_PREFIX_H
/* Prefix libopus's bundled ogg_* functions so they never collide with libtremor's ogg_* */
#define ogg_page_version        opus_ogg_page_version
#define ogg_page_continued      opus_ogg_page_continued
#define ogg_page_bos            opus_ogg_page_bos
#define ogg_page_eos            opus_ogg_page_eos
#define ogg_page_granulepos     opus_ogg_page_granulepos
#define ogg_page_serialno       opus_ogg_page_serialno
#define ogg_page_pageno         opus_ogg_page_pageno
#define ogg_page_packets        opus_ogg_page_packets
#define ogg_packet_clear        opus_ogg_packet_clear
#define ogg_stream_init         opus_ogg_stream_init
#define ogg_stream_clear        opus_ogg_stream_clear
#define ogg_stream_reset        opus_ogg_stream_reset
#define ogg_stream_reset_serialno opus_ogg_stream_reset_serialno
#define ogg_stream_destroy      opus_ogg_stream_destroy
#define ogg_stream_check        opus_ogg_stream_check
#define ogg_stream_eos          opus_ogg_stream_eos
#define ogg_page_checksum_set   opus_ogg_page_checksum_set
#define ogg_stream_iovecin      opus_ogg_stream_iovecin
#define ogg_stream_packetin     opus_ogg_stream_packetin
#define ogg_stream_pageout      opus_ogg_stream_pageout
#define ogg_stream_pageout_fill opus_ogg_stream_pageout_fill
#define ogg_stream_flush        opus_ogg_stream_flush
#define ogg_stream_flush_fill   opus_ogg_stream_flush_fill
#define ogg_sync_init           opus_ogg_sync_init
#define ogg_sync_clear          opus_ogg_sync_clear
#define ogg_sync_reset          opus_ogg_sync_reset
#define ogg_sync_destroy        opus_ogg_sync_destroy
#define ogg_sync_check          opus_ogg_sync_check
#define ogg_sync_buffer         opus_ogg_sync_buffer
#define ogg_sync_wrote          opus_ogg_sync_wrote
#define ogg_sync_pageseek       opus_ogg_sync_pageseek
#define ogg_sync_pageout        opus_ogg_sync_pageout
#define ogg_stream_pagein       opus_ogg_stream_pagein
#define ogg_stream_packetout    opus_ogg_stream_packetout
#define ogg_stream_packetpeek   opus_ogg_stream_packetpeek
#endif
