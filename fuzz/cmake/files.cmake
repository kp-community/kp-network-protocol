# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of files at level 2 (fuzz_files.c): a client's table and fetch and a server's table and send,
# joined, against a model of 12.1-12.5. fuzz_files (clang-fuzz) and fuzz.files.smoke (every preset) over
# fuzz/corpus/files/seeds.txt. tools/check.py gives fuzz_files the dictionary fuzz/dict/files.txt.
kpnp_add_fuzz(NAME files SOURCES fuzz_files.c CORPUS corpus/files/seeds.txt LABELS files)
