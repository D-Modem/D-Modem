# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# The tests known to fail now and then (each an open intermittent, most
# of them under a loaded machine): ctest runs them last, after every
# other test it runs, and one at a time, with nothing else beside them.
# They keep their own labels and have the label flaky as well
# (ctest -L flaky runs only them, -LE flaky all but them).
#
# How (test_logs.cmake, gtest.cmake): the other tests require the
# fixture dmodem_steady, whose cleanup test dmodem_flaky_gate runs once
# they have all ended; these depend on that test instead (DEPENDS) and
# run serially (RUN_SERIAL).  Run on their own (ctest -R ...), there is
# no gate to wait for.  A gtest program's tests get this from an include
# file after its discovery (dmodem_gtest), the others when added
# (dmodem_add_test).
#
# Each by its ctest name: <suite>.<test> for a gtest program's.

# (Taken off on 2026-12-25 after 15 to 30 runs each under a full CPU
# load, and no failure in CI since 2026-12-10: agere_v90_reneg_open,
# broadcom_fax_97_broadcom_sends, open_v90a_alaw, ess_fax_96_open_sends,
# open_vcvm_amrwb2385; dmodemd_alsa once its speaker check waited for the
# file's last write.  dmodemd_usb taken off then too: 15 runs under
# load passed, and it failed in no CI run since 2026-11-20; a failed
# run prints a digest of its logs.)
set(DMODEM_FLAKY_TESTS)
