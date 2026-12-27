"""MTP's control endpoint and bulk-out reads (test 44, build 45). A copy to the RG Cube's SD card
stopped the whole USB device, MTP and USB adb: SendObject's create waited 5-10 s for the card's
writeback (exFAT, dirsync), no USB read was queued meanwhile, the host gave up on the transfer, and
the class request it then sent (Cancel, Get Device Status) was never answered, because
MtpFfsCompatHandle (sys.usb.ffs.aio_compat) never read the FunctionFS ep0. On the Cube's dwc3 an
unanswered request leaves EP0 out of its SETUP phase, and the controller then ends no transfer on
any endpoint (End Transfer timeouts on all of them at the unplug).

The patch gives ep0 a thread of its own (MtpFfsEp0.h) and the compat handle a bulk-out reader that
reads a data phase ahead while the MTP thread waits for storage (MtpUsbReadAhead.h). Both headers
stand alone; their host test (tests/fixtures/mtp_ep0/MtpEp0_test.cpp) runs here with g++. Their
use in libmtp is checked in the patch's text. A slow test builds AOSP's own MtpFfsHandle_test,
with its new ep0, storage-stall and read-ahead cases, on the host against an AOSP tree's
googletest (AOSP=<tree>).
"""
import os
import re
import shutil
import subprocess
import tempfile

from tests import util
from tests.unit import test_monitor_audio as audio
from tests.unit import test_nano_units as nano
from tests.unit import test_screen_arrangement as arrangement

MTP = "frameworks/av/media/mtp/"
EP0 = MTP + "MtpFfsEp0.h"
READ_AHEAD = MTP + "MtpUsbReadAhead.h"
FIXTURES = os.path.join(util.TESTS, "fixtures", "mtp_ep0")
TEST = os.path.join(FIXTURES, "MtpEp0_test.cpp")
BASE = "0bc531e2d64698316f28cedc8992ffa0e44f1a76"   # scripts/aosp/system.sh
TESTS = ("MtpEp0.OnlyTheMtpClassRequestsAreAnswered", "MtpEp0.TheStatusIsFourBytesCutToTheHostsLength",
         "MtpEp0.ACancelIsTakenOnce", "MtpEp0.GetDeviceStatusIsAnsweredAtOnce",
         "MtpEp0.ACancelIsBusyUntilTheMtpThreadTakesIt", "MtpEp0.ADeviceResetCancelsToo",
         "MtpEp0.EverythingElseIsStalledAndCancelsNothing", "MtpEp0.ADisabledFunctionEndsTheSession",
         "MtpEp0.AnUnboundFunctionEndsTheSession",
         "MtpEp0.AControlEndpointThatClosesEndsTheSession",
         "MtpEp0.StopEndsTheThreadAtOnce", "MtpEp0.AStuckDataStageIsLeftBehind",
         "MtpReadAhead.ACommandContainerIsKnown", "MtpReadAhead.OnDemandReadsAreTheHandlesOwnSizes",
         "MtpReadAhead.AShortPacketEndsARead", "MtpReadAhead.AZeroLengthPacketIsReadAsNothing",
         "MtpReadAhead.AnErrorIsPassedOn", "MtpReadAhead.TheDataPhaseIsTakenWhileTheMtpThreadIsBusy",
         "MtpReadAhead.WithoutItTheHostIsHeldBack", "MtpReadAhead.UpToAShortPacketForAnUnknownLength",
         "MtpReadAhead.WhatIsHeldIsBounded", "MtpReadAhead.AReadThatNeverReturnsIsLeftBehind",
         "MtpReadAhead.ACancelDropsUpToTheNextCommand",
         "MtpReadAhead.ACancelInAWriteTakesNothingOfTheNextTransfer", "MtpReadAhead.AnUntakenDataPhaseIsDrained",
         "MtpReadAhead.AFinishedDataPhaseDropsNothing", "MtpReadAhead.WakeEndsAWaitingRead",
         "MtpReadAhead.ACommandThatEndsAReadIsFound", "MtpReadAhead.ACancelMidTransferKeepsTheCommandThatEndsARead",
         "MtpReadAhead.ACancelKeepsAHeldCommandThatEndsARead", "MtpReadAhead.StopInterruptsAReadInFlight",
         "MtpReadAhead.AnEndpointHeldByAnotherReadIsWaitedOut")
# AOSP's MtpFfsHandle_test, both handles where it types them for both.
AOSP_TESTS = 55


class MtpEp0(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = audio.sections(cls.patch)
        cls.ep0 = arrangement.new_file(cls.patch, EP0)
        cls.read_ahead = arrangement.new_file(cls.patch, READ_AHEAD)

    def added(self, rel):
        return audio.added(self.sections[MTP + rel])

    def removed(self, rel):
        return "\n".join(l[1:] for l in self.sections[MTP + rel] if l.startswith("-") and not l.startswith("---"))

    def after(self, rel):
        """The section's hunks as the patch leaves them: context and added lines."""
        return "\n".join(l[1:] for l in self.sections[MTP + rel] if l[:1] in " +" and not l.startswith("+++"))

    def test_host_test(self):
        """The control thread's answers, stalls, cancel and shutdown, and the read-ahead's requests,
        bounds, drops and stop, over SOCK_SEQPACKET pairs standing in for ep0 and the endpoint."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        self.assertIsNotNone(self.ep0, "the patch doesn't create " + EP0)
        self.assertIsNotNone(self.read_ahead, "the patch doesn't create " + READ_AHEAD)
        work = tempfile.mkdtemp(prefix="thimsy-mtp-")
        try:
            for name, text in (("MtpFfsEp0.h", self.ep0), ("MtpUsbReadAhead.h", self.read_ahead)):
                with open(os.path.join(work, name), "w", encoding="utf-8") as f:
                    f.write(text)
            exe = os.path.join(work, "mtp_ep0")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", nano.GTEST,
                                    "-I", work, TEST, "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe], timeout=120))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n%d tests, 0 failed\n$" % len(TESTS))
        for name in TESTS:
            self.assertIn("[       OK ] %s\n" % name, proc.stdout)

    def test_headers_stand_alone(self):
        """Only the C++ and system headers (no libbase or liblog), so the host test runs the shipped
        files; the handles log what they report through LOG."""
        for text in (self.ep0, self.read_ahead):
            for inc in re.findall(r"#include (.*)", text):
                self.assertRegex(inc, r"^<[a-z0-9_/]+(\.h)?>$")
                self.assertNotIn("android", inc)

    def test_ep0_has_one_reader(self):
        """The control thread starts with each handle and is the only reader of ep0: the old
        handleEvent and handleControlRequest are gone, and the AIO handle's transfers wait for the
        thread's notices instead of polling ep0."""
        self.assertIn('#include "MtpFfsEp0.h"', self.added("MtpFfsHandle.h"))
        self.assertIn("    mtpep0::MtpEp0 mEp0;", self.added("MtpFfsHandle.h"))
        for gone in ("int MtpFfsHandle::handleEvent() {", "int MtpFfsHandle::handleControlRequest(",
                     "    mPollFds[0].fd = mControl;", "            if (handleEvent() == -1) {"):
            self.assertIn(gone, self.removed("MtpFfsHandle.cpp"))
        cpp = self.added("MtpFfsHandle.cpp")
        for line in ("    startControlThread(nullptr);\n    mPollFds[0].fd = mIoEvent;",
                     "            if (int stop = controlStop()) {",
                     "    mEp0.state().deviceCanceled = true;",
                     "    mEp0.start(mControl,",
                     "static_assert(mtpep0::kReqCancel == MTP_REQ_CANCEL"):
            self.assertIn(line, cpp)
        self.assertIn("    stopControlThread();\n    io_destroy(mCtx);", self.after("MtpFfsHandle.cpp"))
        self.assertIn("    int handleEvent();", self.removed("MtpFfsHandle.h"))
        self.assertNotIn("handleEvent", self.added("MtpFfsHandle.h") + cpp)

    def test_compat_handle_reads_through_the_read_ahead(self):
        """Every bulk-out read, the trailing zero-length one too, goes through the read-ahead's
        thread; a cancel or a disabled function ends reads and writes; a failed read keeps its errno
        (ECANCELED, not EIO); the endpoint the handle opened is non-blocking, so a read on a disabled
        endpoint fails instead of waiting for the next host."""
        cpp = self.added("MtpFfsCompatHandle.cpp")
        for line in ("    int ret = mReadAhead->read(fd, data, len, [this] { return controlStop(); });",
                     "        if (errno == EAGAIN) errno = ESHUTDOWN;",
                     "        if (readHandle(mBulkOut, data, packet_size) != 0) {",
                     "            if (file_length != MAX_MTP_FILE_SIZE && ret >= 0 && ret < static_cast<int>(length)) {",
                     "        if (int stop = controlStop()) {\n"
                     "            if (stop == ECANCELED && mReadAhead) mReadAhead->canceled(mBulkOut);",
                     "    const bool ownBulkOut = mBulkOut < 0;",
                     "        if (flags < 0 || fcntl(mBulkOut, F_SETFL, flags | O_NONBLOCK) < 0) {",
                     "    mReadAhead = std::make_unique<mtpusb::ReadAhead>(mMaxRead, READ_AHEAD_MAX,",
                     "    startControlThread([readAhead] { readAhead->wake(); });",
                     "constexpr size_t READ_AHEAD_MAX = 32 * 1024 * 1024;",
                     "void MtpFfsCompatHandle::close() {\n    stopControlThread();\n"
                     "    if (mReadAhead) mReadAhead->stop();\n    MtpFfsHandle::close();\n}",
                     # close() interrupts a read in flight, and an EAGAIN on an endpoint that is up
                     # (another read holds its lock) is waited out, not taken for a disabled one.
                     "    mReadAhead->setInterruptSignal(SIGURG);",
                     "        return ioctl(fd, FUNCTIONFS_ENDPOINT_DESC, reinterpret_cast<unsigned long>(&desc)) == 0;"):
            self.assertIn(line, cpp)
        body = self.after("MtpFfsCompatHandle.cpp")
        self.assertLess(body.index("    mReadAhead->setEnabledProbe("), body.index("    mReadAhead->start();"))
        self.assertIn("        if (TEMP_FAILURE_RETRY(::read(mBulkOut, data, packet_size)) != 0) {",
                      self.removed("MtpFfsCompatHandle.cpp"))
        self.assertNotIn("::read(", cpp)

    def test_a_failed_last_write_is_reported(self):
        """sendFile's loop looks at a failed write only when it comes round again, so the last
        piece's (all of a file under 3 MB) was lost and the host's cancel was answered with OK:
        it is looked at after the loop, before the empty packet that ends the object."""
        body = self.after("MtpFfsCompatHandle.cpp")
        self.assertIn("            write = false;\n        }\n    }\n", body)
        check = body.index("    if (error == -1) {\n        return -1;\n    }\n")
        self.assertLess(check, body.index("        // If the last packet wasn't short, send a final empty packet"))

    def test_the_server_reads_the_data_phase_ahead(self):
        """SendObject tells the handle the rest of the data phase before the create (the same length
        receiveFile reads), ends it whatever happened, logs slow storage steps, and gives no response
        to a cancel during its first packet either."""
        cpp = self.added("MtpServer.cpp")
        for line in ("    if (ret == MTP_BUFFER_SIZE) {\n"
                     "        mHandle->readAhead(mSendObjectFileSize == 0xFFFFFFFF ? 0xFFFFFFFF\n"
                     "                : static_cast<uint32_t>(mSendObjectFileSize - initialData));\n    }",
                     "    mHandle->endReadAhead();",
                     '    logSlowStorage("create", mSendObjectHandle, step);',
                     '        logSlowStorage("mkdir", handle, step);',
                     "    if (ms >= 500) {",
                     "        result = errno == ECANCELED ? MTP_RESPONSE_TRANSACTION_CANCELLED : MTP_RESPONSE_GENERAL_ERROR;"):
            self.assertIn(line, cpp)
        body = self.after("MtpServer.cpp")
        ahead = body.index("        mHandle->readAhead(")
        self.assertLess(ahead, body.index("    mfr.fd = open(mSendObjectFilePath, O_RDWR | O_CREAT | O_TRUNC"))
        # After the folder's early return: a folder has no more data.
        self.assertIn("        return result;\n    }\n\n    // Thimsy: the rest of the data phase may be read ahead", body)
        self.assertLess(body.index("    mHandle->endReadAhead();"),
                        body.index("    mDatabase->endSendObject(mSendObjectHandle, result == MTP_RESPONSE_OK);"))

    def test_other_handles_need_nothing(self):
        """The two new IMtpHandle calls have empty defaults: MtpDevHandle (the kernel's f_mtp), the
        AIO handle and the fuzzer's mock are unchanged."""
        h = self.added("IMtpHandle.h")
        self.assertIn("    virtual void readAhead(uint32_t length) { (void)length; }", h)
        self.assertIn("    virtual void endReadAhead() {}", h)
        for rel in ("MtpDevHandle.h", "MtpDevHandle.cpp", "tests/MtpFuzzer/MtpMockHandle.h"):
            self.assertNotIn(MTP + rel, self.sections)

    def test_aosp_test_cases(self):
        """AOSP's MtpFfsHandle_test has the new cases (run by test_aosp_test_on_host)."""
        t = self.added("tests/MtpFfsHandleTest/MtpFfsHandle_test.cpp")
        for name in ("testGetDeviceStatusAnswered", "testCancelBusyUntilTaken", "testDeviceResetCancels",
                     "testOtherRequestsStalled", "testDisabledFunctionEndsTheSession",
                     "testWithoutReadAheadTheHostWaits", "testReadAheadWhileStorageIsBusy",
                     "testCancelWhileStorageIsBusy", "testUntakenDataPhaseIsDrained",
                     "testDisableEndsAWaitingRead", "testReadAheadOver4GShortTail",
                     "testReadAheadKnownLengthPacketBoundaryTail",
                     "testCancelInTheLastPieceSent"):
            self.assertIn(name + ")", t)

    @util.slow
    def test_aosp_test_on_host(self):
        """AOSP's MtpFfsHandle_test, both handles, built with g++ from BASE plus the patch's libmtp
        sections, the tree's googletest and libasyncio, and tests/fixtures/mtp_ep0/shim for libbase's
        logging, properties and test_utils."""
        gxx = shutil.which("g++")
        git = shutil.which("git")
        gtest = os.path.join(util.AOSP, "external/googletest/googletest")
        if not gxx or not git:
            self.skipTest("g++ or git isn't on PATH")
        if not os.path.isdir(gtest) or not os.path.isdir(os.path.join(util.AOSP, ".git")):
            self.skipTest("no AOSP tree at %s" % util.AOSP)
        work = self.path("w")
        os.makedirs(work)
        archive = subprocess.run([git, "-C", util.AOSP, "-c", "core.autocrlf=false", "archive", BASE, MTP.rstrip("/")],
                                 capture_output=True, timeout=300)
        self.assertEqual(archive.returncode, 0, archive.stderr.decode(errors="replace"))
        tar = subprocess.run(["tar", "-x", "-C", work], input=archive.stdout, capture_output=True, timeout=120)
        self.assertEqual(tar.returncode, 0, tar.stderr.decode(errors="replace"))
        self.assertOk(util.run([git, "apply", "--include=" + MTP + "*",
                               util.thimsy_patch_file(self.tmp)], cwd=work, timeout=300))
        mtp = os.path.join(work, MTP)
        objs = []
        cxx = [gxx, "-std=c++17", "-O1", "-pthread", "-DMTP_DEVICE", "-DMTP_HOST", "-include", "unistd.h",
               "-I", os.path.join(FIXTURES, "shim"), "-I", mtp, "-I", os.path.join(util.AOSP, "system/libbase/include"),
               "-I", os.path.join(util.AOSP, "system/core/libasyncio/include"), "-I", os.path.join(gtest, "include")]
        units = [(os.path.join(gtest, "src/gtest-all.cc"), ["-I", gtest, "-w"]),
                 (os.path.join(gtest, "src/gtest_main.cc"), ["-I", gtest, "-w"]),
                 (os.path.join(util.AOSP, "system/core/libasyncio/AsyncIO.cpp"), ["-w"]),
                 (os.path.join(mtp, "MtpDescriptors.cpp"), ["-w"]),
                 (os.path.join(mtp, "PosixAsyncIO.cpp"), ["-w"]),
                 (os.path.join(mtp, "MtpFfsHandle.cpp"), ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                                                          "-Wno-attributes", "-Wno-maybe-uninitialized"]),
                 (os.path.join(mtp, "MtpFfsCompatHandle.cpp"), ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                                                                "-Wno-attributes", "-Wno-maybe-uninitialized"]),
                 (os.path.join(mtp, "tests/MtpFfsHandleTest/MtpFfsHandle_test.cpp"), ["-w"])]
        for i, (src, flags) in enumerate(units):
            obj = os.path.join(work, "%d.o" % i)
            self.assertOk(util.run(cxx + flags + ["-c", src, "-o", obj], timeout=600))
            objs.append(obj)
        exe = os.path.join(work, "mtp_ffs_handle_test")
        self.assertOk(util.run([gxx, "-pthread"] + objs + ["-o", exe], timeout=300))
        proc = self.assertOk(util.run([exe], cwd=work, timeout=600, env={"TMPDIR": work}))
        self.assertIn("[  PASSED  ] %d tests." % AOSP_TESTS, proc.stdout)
