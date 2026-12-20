# SPDX-License-Identifier: GPL-2.0-or-later
# unit.codec_args: the argument checks of the codec headers (kpnp/codec/*.h) and the arithmetic helpers.
# api.codec_usage: the flows of Appendix A.2 written from the caller's side, public headers only.
kpnp_add_test(NAME unit.codec_args SOURCES api/test_codec_args.c LABELS "unit;api;codec")
kpnp_add_test(NAME api.codec_usage SOURCES api/test_codec_usage.c LABELS "api;codec")
foreach(tgt t_unit_codec_args t_api_codec_usage)
	target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
endforeach()
