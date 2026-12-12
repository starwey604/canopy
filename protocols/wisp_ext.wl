// SPDX-License-Identifier: Apache-2.0
version 1;

// Positive RPC rejections. Zero means success; Wirelink errors are negative.
enum WispStatus @id(100) {
  WISP_BAD_PARAM = 1;
  WISP_BAD_STATE = 2;
  WISP_BAD_SEQ = 3;
  WISP_BAD_HEADER = 4;
  WISP_CAN_ACTIVE = 5;
  WISP_FLASH_ERR = 6;
  WISP_CRC_MISMATCH = 7;
  WISP_BOOT_MARK_ERR = 8;
  WISP_BUSY = 9;
  WISP_NET_DOWN = 10;
  WISP_IO_ERR = 11;
  WISP_NOT_SUPPORTED = 12;
  WISP_ABORTED = 13; // last_err only
}

// Extend via new bits and optional fields, keeping existing IDs and bounds.
enum CapabilityFlag @id(101) {
  WISP_CAP_CAN_FD = 1;
  WISP_CAP_HW_TIMESTAMP = 2;
  WISP_CAP_ISO_POWER_GATE = 4;
  WISP_CAP_PERIODIC_TX = 8;
  WISP_CAP_LINK_DIAG = 16;
  WISP_CAP_MCUBOOT_INFO = 32;
  // Bits 6..8 reserved for encrypted OTA, WispScope and bulk streaming.
  WISP_CAP_FW_OTA = 512;
}
enum SlotFlag @id(102) {
  WISP_SLOT_ENABLED = 1;
  WISP_SLOT_IDE = 2;
  WISP_SLOT_FDF = 4;
  WISP_SLOT_BRS = 8;
  WISP_SLOT_RTR = 16;
}
enum SchedAction @id(103) {
  WISP_SCHED_STOP = 0;
  WISP_SCHED_START = 1;
  WISP_SCHED_CLEAR = 2;
}
enum OtaState @id(104) {
  WISP_OTA_IDLE = 0;
  WISP_OTA_RECEIVING = 1;
  WISP_OTA_READY = 2;
  WISP_OTA_ERROR = 3;
}

// Wirelink v1 routes by message ID: even empty requests and acknowledgments
// must be distinct across RPCs. Request IDs retain the original op numbers.
message GetCapabilitiesRequest @id(1) {}
message Capabilities @id(257) {
  uint32 caps_flags @id(1);
  uint8 fw_major @id(2);
  uint8 fw_minor @id(3);
  uint8 fw_patch @id(4);
  uint8 max_sched_slots @id(5);
  uint8 max_can_channels @id(6);
  uint32 can_core_clk_hz @id(7);
  uint32 timestamp_hz @id(8);
  uint32 pma_bytes @id(9);
  uint32 flash_slot_bytes @id(10);
  uint32 sram_bytes @id(11);
  uint16 max_ota_chunk_bytes @id(12);
}
message GetDeviceInfoRequest @id(2) {}
message DeviceInfo @id(258) {
  bytes<12> uid @id(1);
  bool img_confirmed @id(2);
  uint8 active_slot @id(3);
  uint64 uptime_ms @id(4);
  uint32 timestamp_us @id(5);
  uint32 reset_count @id(6); // zero if unavailable
}
message LinkDiagRequest @id(3) { uint8 channel @id(1); }
message LinkDiag @id(259) {
  uint8 channel @id(1);
  uint8 can_state @id(2); // active, warning, passive, bus-off, stopped
  uint8 tx_err_cnt @id(3);
  uint8 rx_err_cnt @id(4);
  bool iso_en_active @id(5);
  bool channel_started @id(6);
  uint8 sched_active_mask @id(7);
  uint32 sched_tx_ok @id(8);
  uint32 sched_tx_err @id(9);
  uint32 rx_overruns @id(10);
}
message EchoRequest @id(15) { bytes<64> data @id(1); }
message EchoPayload @id(271) { bytes<64> data @id(1); }

message SchedSetRequest @id(16) {
  uint8 slot @id(1); // 0..7 on FD
  uint8 channel @id(2);
  uint8 flags @id(3);
  uint8 dlc @id(4);
  uint32 period_us @id(5); // 500..10000000
  uint32 can_id @id(6);
  bytes<64> data @id(7);
}
message SchedSetResponse @id(272) {}
message SchedSlotRequest @id(17) { uint8 slot @id(1); }
message SchedSlotStatus @id(273) {
  SchedSetRequest cfg @id(1);
  uint32 tx_ok @id(2);
  uint32 tx_err @id(3);
}
message SchedCtrlRequest @id(18) {
  SchedAction action @id(1);
  uint8 slot_mask @id(2);
}
message SchedCtrlResponse @id(274) {}

message ImageVersion @id(105) {
  uint8 major @id(1);
  uint8 minor @id(2);
  uint16 revision @id(3);
  uint32 build_num @id(4);
}
message OtaInfoRequest @id(32) {}
message OtaInfoResponse @id(288) {
  OtaState state @id(1);
  uint8 last_err @id(2); // 0 or WispStatus
  bool img_confirmed @id(3);
  uint8 swap_type @id(4);
  bool slot1_valid @id(5);
  bool reboot_pending @id(6);
  uint16 max_chunk_bytes @id(7);
  uint32 max_image_bytes @id(8);
  uint32 erase_block_bytes @id(9);
  uint32 expected_size @id(10);
  uint32 bytes_written @id(11);
  uint32 expected_crc32 @id(12);
  uint32 actual_crc32 @id(13);
  ImageVersion slot0_ver @id(14);
  ImageVersion slot1_ver @id(15);
  uint32 slot1_img_size @id(16);
}
message OtaBeginRequest @id(33) {
  uint32 image_size @id(1);
  uint32 crc32 @id(2);
  uint32 flags @id(3); // zero
}
message OtaBeginResponse @id(289) {}
message OtaWriteRequest @id(34) {
  uint32 seq @id(1); // sequential from zero
  bytes<192> data @id(2);
}
message OtaWriteResponse @id(290) {}
message OtaFinishRequest @id(35) { bool permanent @id(1); }
message OtaFinishResponse @id(291) {}
message OtaAbortRequest @id(36) {}
message OtaAbortResponse @id(292) {}
message OtaConfirmRequest @id(37) {}
message OtaConfirmResponse @id(293) {}
message RebootRequest @id(38) { uint8 mode @id(1); } // zero: detach and cold reset
message RebootResponse @id(294) {}

rpc GetCapabilities(GetCapabilitiesRequest) -> Capabilities;
rpc GetDeviceInfo(GetDeviceInfoRequest) -> DeviceInfo;
rpc GetLinkDiag(LinkDiagRequest) -> LinkDiag;
rpc Echo(EchoRequest) -> EchoPayload;
rpc SchedSet(SchedSetRequest) -> SchedSetResponse;
rpc SchedGet(SchedSlotRequest) -> SchedSlotStatus;
rpc SchedCtrl(SchedCtrlRequest) -> SchedCtrlResponse;
rpc OtaInfo(OtaInfoRequest) -> OtaInfoResponse;
rpc OtaBegin(OtaBeginRequest) -> OtaBeginResponse;
rpc OtaWrite(OtaWriteRequest) -> OtaWriteResponse;
rpc OtaFinish(OtaFinishRequest) -> OtaFinishResponse;
rpc OtaAbort(OtaAbortRequest) -> OtaAbortResponse;
rpc OtaConfirm(OtaConfirmRequest) -> OtaConfirmResponse;
rpc Reboot(RebootRequest) -> RebootResponse;

node wisp_device {
  handlers = static;
  session_role = server;
  framing = native;
  lease_ms = 2000;
  rx_slots = 2;
  tx_reply_slots = 1;
  max_payload = 252;
  serve GetCapabilities;
  serve GetDeviceInfo;
  serve GetLinkDiag;
  serve Echo;
  serve SchedSet;
  serve SchedGet;
  serve SchedCtrl;
  serve OtaInfo;
  serve OtaBegin;
  serve OtaWrite;
  serve OtaFinish;
  serve OtaAbort;
  serve OtaConfirm;
  serve Reboot;
}

node wisp_host {
  session_role = client;
  framing = native;
  lease_ms = 2000;
  max_payload = 252;
  call GetCapabilities;
  call GetDeviceInfo;
  call GetLinkDiag;
  call Echo;
  call SchedSet;
  call SchedGet;
  call SchedCtrl;
  call OtaInfo;
  call OtaBegin;
  call OtaWrite;
  call OtaFinish;
  call OtaAbort;
  call OtaConfirm;
  call Reboot;
}
