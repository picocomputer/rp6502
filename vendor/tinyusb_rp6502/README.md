# TinyUSB host overrides

These are modified copies of TinyUSB host files. The RIA builds them instead of the upstream files. They will not go upstream, so code comments stay short and this file holds the reasons.

Upstream base: `vendor/tinyusb` at master `2d09fd9ba9179ce2ed3853a685d65bfbd35165a6` (2026-12-24).

Each copy is the upstream file at that commit plus only the changes upstream lacks. `diff -u` against upstream shows exactly the changes described here.

## Build

- `src/host/pico/ria.cmake` marks the eight upstream sources `HEADER_FILE_ONLY`, so they are not compiled. It then adds these copies to the RIA target (`rp6502-ria` or `rp6502-ria-w`) with `target_sources`.
- CMake source file properties apply per directory. The VGA builds in `src/host/pico/vga`, so it compiles upstream TinyUSB unmodified, including upstream `rp2040_usb.c` for its device stack.
- hcd_rp2350.c and rp2350_usb.c are copies of upstream's hcd_rp2040.c and rp2040_usb.c. The RIA is an RP2350, and the names say so, as does the HCD's IRQ handler `hcd_rp2350_irq()`.
- The top-level `CMakeLists.txt` sets `PICO_TINYUSB_PATH` to `vendor/tinyusb`, so the SDK uses the submodule instead of its bundled TinyUSB.
- No headers are copied. The copies include upstream headers by their path under TinyUSB's `src/`, for example `host/usbh_pvt.h` and `portable/raspberrypi/rp2040/rp2040_usb.h`. Each copy also includes the RIA's `machine.h` for the placement macros. A new function shared between files is declared in the file that calls it:
  - `hcd_free_ep_count()` (hcd_rp2350.c) is declared in `src/host/pico/ria/usb/usb.c` and feeds the "ep free" status line.
  - `usbh_driver_set_config_failed()` (usbh.c) is declared in cdc_host.c.
  - `tuh_control_xfer_drop()` (usbh.c) is declared in `src/host/pico/ria/usb/msc.c`.
  - `tuh_keep_only_driver()` (usbh.c) is declared in `src/host/pico/ria/usb/usb.c`.
  - `tuh_midi_frame()` (midi_host.c) is declared in `src/host/pico/ria/usb/mid.c`.
  - `std_xram_landed()` (`src/core/api/std.c`) is declared in rp2350_usb.c, which calls it.
- The copies carry upstream's license headers. No copy is reformatted.

| Copy | Upstream, under `vendor/tinyusb/src/` | Summary |
|---|---|---|
| hcd_rp2350.c | portable/raspberrypi/rp2040/hcd_rp2040.c | Upstream plus a patch of about 200 added and 70 removed lines. 32-entry endpoint pool with one shared EP0. NAK parking. No yield to polls. Root port re-reset. A packet that completed before a STALL or RX timeout counts first. RAM placement. |
| rp2350_usb.c | portable/raspberrypi/rp2040/rp2040_usb.c | No "already available" panic. 12-cycle wait in host mode. Host control transfers are single-buffered. Each received packet is reported to `std_xram_landed()`. |
| usbh.c | host/usbh.c | Every failed enumeration stage and a driver's failed set_config are retried. Behind a hub, the other ports enumerate between a port's attempts. Standard IN requests time out per USB 2.0 9.2.6.4. Clears halted endpoints and re-enumerates a device that stops answering. Drops a queued control transfer on request. Keeps one driver's devices on request. |
| hub.c | host/hub.c | Reads the multi-byte status bitmap. Re-enumerates a device whose port the hub disabled and re-powers ports after an over-current. A port's status can go to the caller's buffer. |
| cdc_host.c | class/cdc/cdc_host.c | Fixes the CH34X chip version strand. A failed setup fails the enumeration. Bulk transfers recover after a failure. ACM line requests are always sent. |
| hid_host.c | class/hid/hid_host.c | The report receive and re-arm run from RAM. |
| midi_host.c | class/midi/midi_host.c | Bulk OUT recovers after a failure. The class-specific endpoint descriptor is optional. Adds the `tuh_midi_frame()` wire framer. |
| tusb_fifo.c | common/tusb_fifo.c | No FIFO mutex. |

**Strand:** an enumeration failure that returns without ending the enumeration. usbh keeps `enumerating_daddr` set, so every later attach waits.

## hcd_rp2350.c

Upstream now runs every transfer on EPX and schedules interrupt endpoints in software, as this copy did before upstream. The copy is upstream plus the changes below.

Upstream's RP2040 blocks (`#ifndef HAS_STOP_EPX_ON_NAK`) are left in, compiled out, so the patch stays small. One of them calls `epx_next_pending()` with upstream's single argument and would not compile if enabled.

### RP2350 only, RAM placement

- The file stops the build with `#error` on anything but the RP2350 and then defines `HAS_STOP_EPX_ON_NAK`.
- The IRQ handler is renamed `hcd_rp2350_irq()` and is `HOST_ISR_FUNC` from the RIA's `machine.h`: it runs from RAM with everything it calls inlined, because the RIA runs from flash and no interrupt may reach flash.
- The functions that take `rp2usb_lock` (`hcd_device_close()`, `hcd_edpt_close()`, `hcd_edpt_abort_xfer()`, `hcd_edpt_xfer()`, `hcd_setup_send()`) run with interrupts off for part of their length, so they are `HOST_ISR_FUNC` as well.
- `hcd_init()`, `hcd_edpt_open()`, `hcd_port_reset()`, `hcd_port_connect_status()` and `hcd_free_ep_count()` are `HOST_IN_FLASH_FUNC`.
- The 12-cycle wait before START_TRANS uses a local `wait_12_cycles()` (the SDK's loop, always inline), here and in rp2350_usb.c: LTO leaves `busy_wait_at_least_cycles()` as one shared copy in flash.
- `hcd_edpt_xfer()` starts a transfer on an idle EPX through `epx_switch_ep()`. Upstream calls `rp2usb_xfer_start()`, which logs, and log output is in flash.
- The `pico_trace` in `handle_buf_status_isr()` is removed. It uses `buf_status` before its declaration and does not compile at `CFG_TUSB_DEBUG` 3.

### Endpoint pool

- `EP_POOL_SIZE` is 32. `ep_pool[0]` is EP0 for every address, and entries 1-31 hold all other endpoints. Upstream has 16 entries (`USB_MAX_ENDPOINTS`): entry 0 for address 0's EP0, and each device's EP0 takes one of the other 15. 16 devices and 5 hubs would need 21 entries for EP0 alone.
- Opening a control endpoint only records its max packet size in `ep0_mps[]`. On every control transfer, `ep0_select()` points `ep_pool[0]` at the target by setting `dev_addr`, `ep_addr`, `need_pre` and `max_packet_size`. `edpt_find()` returns `ep_pool[0]` for endpoint 0 at any address, and `hcd_setup_send()` uses it directly.
- A shared EP0 relies on usbh running one control transfer at a time. So `hcd_edpt_abort_xfer(addr, 0)` acts on whatever control transfer `ep_pool[0]` holds, even one for another address.
- `hcd_device_close()` retires `ep_pool[0]` only if it points at the closing address, and never frees it. The other entries are closed as upstream does.
- `hcd_init()` sets `ep_pool[0].dpram_buf` and leaves its type as CONTROL, which keeps EP0 single-buffered (see rp2350_usb.c).
- `hcd_free_ep_count()` counts the free entries among 1-31.

### NAK parking

Upstream switches EPX at every NAK while another transfer is pending. Two always-armed bulk INs that NAK while idle then alternate on every NAK. Core 0 load with the FTDI and CH34X adapters attached, measured on the previous copy:

| Scheme | IRQ/s | Core 0 |
|---|---|---|
| Switch on every NAK | 126k | 28% |
| Parking, everything on EPX (keyboard polled every 1 ms) | 6.2k | 1.7% |

When a bulk or control transfer stops on a NAK, the ISR takes the first case that applies:

1. **An unparked transfer is pending.** The NAKed transfer is parked (its bit is set in `epx_parked`) and EPX switches.
2. **This frame's turn is unused (`epx_nak_turn`).** The next parked transfer after `epx_polled`, in round-robin order, takes EPX and polls until it NAKs. The NAKed transfer is parked and remembered in `epx_turn_from`.
3. **A turn just ended (`epx_turn_from` is set).** EPX goes back to `epx_turn_from` if it is still pending, and the transfer that had the turn is parked.
4. **Nothing else can run.** `STOP_EPX_ON_NAK` is cleared and the same transfer is re-armed, so the hardware keeps polling without an interrupt per NAK.

Cases 2 and 3 fall through to case 4 when they find nothing pending. In every case upstream's code then saves the context and restarts from buffer 0.

- `epx_parked` is a 32-bit mask with one bit per pool entry. A `TU_VERIFY_STATIC` keeps the pool within 32 entries.
- `epx_next_pending(cur, parked)` skips parked transfers unless `parked` is true. Only case 1 passes false.
- Parking a transfer enables HOST_SOF. On each SOF, `sof_service()` drops the parked bits of transfers that are no longer pending. While anything is still parked, it grants one turn, sets `STOP_EPX_ON_NAK` and keeps HOST_SOF on.
- A parked transfer still gets EPX when EPX goes idle, and after an interrupt poll that NAKed. Its bit clears when it takes EPX (`epx_switch_ep()`) or when a transfer is queued on its entry (`hcd_edpt_xfer()`, `hcd_setup_send()`).
- `hcd_init()` and `hcd_deinit()` reset the parking state.

### No yield to polls

- `EPX_YIELD_TO_POLLS` is 0. Upstream lets a due interrupt poll in between the packets of a bulk transfer (upstream commit 7bc8eec5a). This copy keeps a bulk transfer on EPX to its end.
- Why: the RIA's transfers are short, tens of milliseconds at most, so a poll waits at most that long. The yield cost the drive about 7% of its speed.
- Measured on 2026-12-25 on the rig: Release RIA-W with the probe console, 125.8 MB stick, 3 keyboards and 2 mice attached, `hil.py tput`, audio loaded, 16 KB reads.

  | Firmware | KB/s |
  |---|---|
  | Previous base | 1024-1036 |
  | This base, with the yield | 944-964 |
  | This base, without the yield | 1021 |
- Upstream would only need the yield on long transfers. If upstream ever limits it that way, drop this change.

### Low-speed root port

- `sof_service()` schedules the interrupt polls by `sof_frames`, a count of the frames it has seen. Upstream schedules them by `SOF_RD`.
- Why: a low-speed device on the root port gets keep-alives and no SOFs, and `SOF_RD` stands still, while HOST_SOF still fires each frame. A poll scheduled by `SOF_RD` was due once and never again: a low-speed keyboard alone on the root port enumerated and typed nothing.
- Measured on 2026-12-25 with that keyboard: six reads of `SOF_RD` over 250 ms all gave 2011, with `SIE_CTRL` at `KEEP_ALIVE_EN` and no `SOF_EN`. With the change, `sof_frames` advances 100 every 100 ms and the keyboard types.
- HOST_SOF is enabled whenever a poll waits, so the count runs while it is needed. A frame missed with interrupts off makes a poll one frame late.
- `hcd_frame_number()` still returns `SOF_RD`, as upstream does.

### Errors

- **BUFF_STATUS without a transfer:** `handle_buf_status_isr()` clears and ignores a buffer completion while EPX is not busy. A packet that completed after a transfer's STOP is not applied to a transfer queued on the same entry since.
- **A packet before a STALL or RX timeout:** the STALL branch and the failing RX timeout branch call `handle_buf_status_isr()` first when EPX has a buffer completion pending. They then act only if EPX still holds the same, busy transfer. Upstream handles the failure first, and failing the transfer drops the completed buffer: its bytes are not counted and its toggle stays advanced.

### Root port reset

- The SIE resets the bus itself on attach, so the first `hcd_port_reset()` after an attach does nothing (`root_bus_reset`).
- Any later call drops `USB_PWR.VBUS_DETECT` for `ROOT_RERESET_LOW_US` (1000 us). Such calls come from usbh's enumeration retries, usbh's re-attach of a configured device that stops answering, or `tuh_rhport_reset_bus()`. The controller then re-runs its debounce and bus reset: DISC, then CONN about 150 ms later, then a fresh attach.
- The DISC's remove event ends the enumeration in flight. If usbh's connect check after the reset runs first, that check ends it instead, because `hcd_port_connect_status()` reports disconnected while `root_rereset` is set.
- There are at most `ROOT_RERESET_MAX` (3) re-resets per plug-in. The DISC of a re-reset keeps the count, and a real unplug clears it. A call past the cap does nothing, so that retry runs without a bus reset.
- The HOST_CONN_DIS handler acknowledges `SIE_STATUS.SPEED` before reading the speed (upstream acknowledges after), so a fast DISC then CONN raises the interrupt again instead of being lost.
- Upstream's `hcd_port_reset()` is a TODO (pico-feedback #387), so usbh's retries get no bus reset there.
- On the root port, these re-resets, usbh's in-place retries (`CFG_TUH_ENUM_ATTEMPT_MAX`) and upstream's root port re-post (`USBH_ENUM_ROOT_RETRY_MAX`) all apply. See "Unverified on hardware".

### Measured hardware behaviour

Measured on 2026-11-07 on an RP2350 with a full-speed hub, a low-speed keyboard behind it, FTDI and CH34X serial adapters and a USB stick. Each fact names the code that handles it now.

- **Slot, IN with the wrong DATA PID:** the slot never ACKs it, and the device repeats it forever.
  - Meanwhile, EPX takes bogus `FULL|LAST|LEN 0` completions at each poll and later stalls (SIE `SM_STATE` 9, no interrupt).
  - USB, telnet and the main loop's blocking CDC calls then hang until reboot. This was reproduced twice.
  - A slot STALL plus bus errors also stalled EPX.
  - This matches raspberrypi/pico-feedback #394.
  - Now: upstream leaves the slots unused.
- **Slot polls:** they raise no TRANS_COMPLETE, and a poll to an absent address raises nothing. Now: upstream leaves the slots unused.
- **EPX, IN with the wrong DATA PID:** only DATA_SEQ latches. The controller ACKs and drops the packet and raises no BUFF_STATUS. The buffer stays armed, and the next packet arrives normally. This contradicts datasheet 12.7.3.9.2. Now: upstream's code. It stops, gives the toggle back and restarts the transfer, up to `EPX_DATA_SEQ_RETRY_MAX` (3) times in a row, then fails it. The measurement says the stop is not needed.
- **With every transfer on EPX:** a toggle error on the keyboard or the FTDI gave one DATA_SEQ, and the device resynced. A halted keyboard endpoint gave one STALLED. Now: upstream's code, with usbh.c's halt clear.
- **EPX RX timeout:** the controller retries every ~4.5 us until `STOP_TRANS`. One more RX_TIMEOUT lands ~4 us after the STOP. Now: upstream's code. It fails the transfer at the third timeout in a row (`EPX_RX_TIMEOUT_MAX`), reports at the STOP, and holds EPX by time afterwards.
- **EPX, short packet on a double-buffered IN:** the controller ends the transfer itself, as datasheet 12.7.5 says for `SIE_STATUS.RX_SHORT_PACKET` ("Host: the current transfer will be stopped early"). With the FTDI's reads made two packets long, 3489 short packets ended a double-buffered IN. In the 30 us after each, neither NAK_REC nor ACK_REC latched and the other buffer never went FULL, so no further IN token was sent. Now: upstream's code in rp2040_usb.c, which still writes `STOP_TRANS` and waits for it to clear.
- **Control STALL:** STALL_REC latches, and the EPX buffer reads FULL with LEN 0. Now: upstream's STALL branch, after this copy takes the buffer completion (see "Errors").
- **`USB_PWR.VBUS_DETECT`:** dropping it, for 1000 us or even 0 us, re-runs the controller's 100 ms debounce and 50 ms bus reset. DISC follows, then CONN about 150 ms later, and everything on the port re-enumerates. Now: this copy's `hcd_port_reset()`.
- **`SIE_STATUS.SPEED`:** reads the same before and after it is acknowledged. Now: this copy acknowledges it first.
- **HOST_SOF:** fires with `KEEP_ALIVE_EN` alone (measured on a full-speed bus). A low-speed root gets only `KEEP_ALIVE_EN` and a full-speed root gets `SOF_EN`. A low-speed keyboard alone on the root port worked. Now: this copy, which counts the HOST_SOFs to schedule polls, see "Low-speed root port".
- **EP_RX_ERROR:** works in host mode. The EP0 bits report EPX and the EPn bits report slot n. The HCD does not use it.

## rp2350_usb.c

The RIA is an RP2350 USB host and builds no device stack (`CFG_TUD_ENABLED` is 0). Upstream's device and RP2040 errata code is left in the copy. The VGA's device stack builds upstream's rp2040_usb.c.

- `bufctrl_write32()` and `bufctrl_write16()` have no "already available" `panic()`. It prints through stdio, which is in flash, from the interrupt.
- `bufctrl_write32()` and `bufctrl_write16()` wait 12 cycles before setting AVAILABLE in host mode too, as datasheet 12.7.3.7.1 requires, with the local `wait_12_cycles()`. Upstream skips the wait in host mode because the host starts every transaction. However, the controller moves to the second buffer of a double-buffered EPX transfer on its own.
- `rp2usb_buffer_start()` double-buffers only bulk transfers in host mode: the test is `transfer_type != TUSB_XFER_BULK`. Upstream single-buffers host interrupt transfers only.
  - Control: upstream report #3875 says double-buffered control IN truncates. It has not been reproduced here, but single-buffering EP0 is cheap hardening. The HCD keeps `ep_pool[0]` at type CONTROL for this.
- **Received data:** after each IN packet is copied to the transfer's buffer, the copy calls `std_xram_landed()`. When the buffer is the range of a running `read_xram`, std.c starts forwarding those bytes to the VGA at once instead of after the whole read returns. Upstream has no such call.
- `rp2usb_init()` is `HOST_IN_FLASH_FUNC`.

## usbh.c

The changes cover failed enumeration, the control transfer deadline, recovery of configured devices, queued control transfers, keeping one driver's devices, and the event queue.

### Failed enumeration

Upstream ends a failed enumeration itself: `enum_failed()` closes the class drivers and disables a hub child's port. Upstream retries only a FAILED or TIMEOUT request and a STALLed SET_CONFIGURATION. This copy adds:

- **New `usbh_driver_set_config_failed(daddr)`:** a class driver whose set_config failed calls it, and the enumeration is retried or fails. Upstream gives drivers no way to fail set_config. The function acts only if the device is configured and is the one being enumerated, so a late callback cannot fail an enumeration at another address. Only cdc_host.c calls it.
- **A retry for every stage failure:** `process_enumeration()` calls `enum_retry()` on any failed stage before it calls `enum_failed()`. `usbh_driver_set_config_failed()` does the same.
  - The exits in `enum_delay_async()`, where a request cannot be queued, end the enumeration as upstream does.
  - The two hub unplug exits, at `ENUM_HUB_RERSET` and `ENUM_HUB_CLEAR_RESET_COMPLETE`, call `enum_failed()` directly, so an unplugged device is not retried.
- **Behind a hub, the other ports go first** (`enum_retry()`, `enum_resume()`): a failed attempt records its port in `enum_resume_bus` and its next attempt in `enum_resume_attempt`, then ends through upstream's `enum_failed()`. The usbh task starts that attempt with `enum_resume()` once no enumeration runs and the deferred-attach queue is empty. `tuh_task_event_ready()` reports a waiting resume.
  - Ending the attempt disables the port and gives the hub's status endpoint back, so the hub posts its other new ports while the next attempt runs, and those go before the one after. Upstream holds the enumeration slot for all the attempts, so one device that never answers holds up every other port on the bus.
  - It applies only when `enum_hub_can_disable_port()` is true, so no resume is recorded for a hub that is gone.
  - One port at a time can wait for a resume. A second port that fails meanwhile retries in place, as does the root port.
  - The resume is dropped when an attach or removal arrives for its port or for the whole root port (`process_remove_event()`), or when its hub is removed (`remove_device_tree()`). A new attach on the port starts again at attempt 1.
- **Hub arm given back once per attach (`enum_hub_armed`):** the attach gives the hub's status endpoint back once, at `ENUM_CONFIG_DRIVER` or at its first failed attempt. `enum_resume()` sets the flag, so a resumed attempt neither arms the hub at `ENUM_CONFIG_DRIVER` nor re-arms it in `enum_full_complete()`. The hub's status chain owns the arm from then on.
  - Why: this copy can retry or end an enumeration after the `ENUM_CONFIG_DRIVER` arm, which upstream never does.
- **`ENUM_HUB_CLEAR_RESET`:** the reset counts as done when C_PORT_RESET is set, or when the port reports PORT_ENABLE without PORT_RESET. In the second case there is nothing to clear, and the enumeration goes straight on. Upstream waits 20 ms more and then fails.
  - Why: the hub status endpoint is armed during an enumeration in three cases: a retry after an `ENUM_CONFIG_DRIVER` arm, a resumed attempt, and the re-attach of a configured device (below). It then reports the port's C_PORT_RESET too, and the status chain may clear it first.
- **Hub port status:** the enumeration's GET_STATUS of its port lands in `_usbh_epbuf.ctrl`, and the enumeration reads it there. Upstream uses the hub's `ctrl_buf` and `hub_port_get_status_local()`. The status chain writes `ctrl_buf` too, and while the status endpoint is armed (above), its GET_STATUS of another port can complete between the enumeration's GET_STATUS and CLEAR(C_PORT_RESET). This needs hub.c's `hub_port_get_status()` change.

Consequences:

- A device that failed all its attempts behind a hub stays disabled until it is replugged or its hub is reset. ClearPortFeature(PORT_ENABLE) raises no port change.
- On the root port, each retry goes through `hcd_port_reset()`, see "Root port reset" under hcd_rp2350.c. A re-reset brings a fresh attach, which starts its own attempts.

### Configured devices

- **Halted endpoints (`edpt_clear_halt()`):** when a non-control transfer completes STALLED, usbh first sends CLEAR_FEATURE(ENDPOINT_HALT). Meanwhile the endpoint stays busy and claimed, so the class cannot re-submit early. On success `hcd_edpt_clear_stall()` resets the data toggle. Then the class gets STALLED as before, and its re-arm works. Upstream only offers `usbh_edpt_clear_stall()` to classes, and only MSC uses it, so a HID, CDC, MIDI, xinput or hub endpoint stays halted until a replug.
  - `edpt_halt_cleared()` returns when `tuh_connected()` is false: upstream fails the request while the device is being removed, and nothing is left to complete. Its `user_data` carries the STALLED transfer's length.
  - If the request cannot be queued, STALLED is delivered at once. The re-arm stalls again, and the clear is retried.
  - Each STALLED counts toward the re-attach below, so an endpoint that stays halted, or a device that refuses the clear, is enumerated again after 1 s instead of looping through CLEAR_FEATURE and STALL.
  - The class dispatch moved into `edpt_xfer_complete()`, which both paths use. It clears busy and claimed only on non-control endpoints, because control transfers never set them. A completion without a driver still asserts, but no longer ends the `tuh_task_ext()` run.
- **Re-attach after 1 s of failures:** when a configured device's non-control transfers have failed for `USBH_FAIL_RESET_MS` (1000 ms), usbh handles an attach for the device's own port, as one from its hub or the root port would be handled. That tears the device down and enumerates it again, with a fresh port reset. Upstream leaves such a device mounted and silent.
  - A run starts at the first result that is not SUCCESS. It ends at any SUCCESS, or when no failure comes for `USBH_FAIL_RESET_MS`. An idle endpoint NAKs, and a NAK completes nothing, so without the gap one transient error would keep a run open until the next one, however much later.
  - Time, not a count, so the reset comes at the same point for any bInterval. Linux `hid_io_error()` does the same for HID.
  - Examples: a device that lost its address (ESD reset, a stray SET_ADDRESS) or sits on a suspended hub port.
  - It acts only while no enumeration runs, the device is not being removed, and `tuh_keep_only_driver()` has not been called. Otherwise the run stays open, and the next failure tries again.
  - The attach is handled at once instead of being queued, so it never goes through the deferred-attach queue.
  - On the root port, the reset is a re-reset through VBUS_DETECT, which counts against the 3 per plug-in in "Root port reset" under hcd_rp2350.c.
  - `fail_ms` (the run's start, 0 for no run) and `fail_last_ms` (its latest failure) are 16-bit stamps in the device state.

### Control transfer deadline

`control_xfer_timeout_ms()` sets the deadline a control transfer gets when the usbh task starts it, and again when `usbh_control_xfer_cb()` resends the SETUP after a FAILED stage, because the device starts the request over. Upstream uses `CFG_TUH_CONTROL_TIMEOUT_MS` for every transfer and keeps the first deadline for its resends.

- A standard request with an IN data stage gets 500 ms per data packet plus 50 ms, plus 200 ms for the host, capped at `CFG_TUH_CONTROL_TIMEOUT_MS` (5 s).
  - USB 2.0 9.2.6.4 requires a device to return each data packet within 500 ms and to finish the status stage within 50 ms of the last one.
  - The 200 ms (`CTRL_EPX_WAIT_MS`) is for the host: the SETUP, the data stage and the status stage can each wait behind the transfer holding EPX. A bulk transfer that never NAKs holds it to the end, up to 65535 bytes, about 60 ms at full speed.
  - The packet count uses the device's bMaxPacketSize0, or 8 when it is not known yet. The 8-byte GET_DESCRIPTOR at address 0 gets 750 ms.
- Every other request keeps 5 s, the general limit of USB 2.0 9.2.6.1: class and vendor requests, and standard requests with no data stage or an OUT one. Linux also uses 5 s for SET_ADDRESS and SET_CONFIGURATION, and the failure seen on the rig is in the data stage.
- FreeBSD gives enumeration descriptor reads 1 s. Linux gives the first descriptor read 5 s (`initial_descriptor_timeout`).

Measured on 2026-11-08, on the previous base, with a SanDisk Cruzer Blade (0781:5567) behind the rig's Realtek 0bda:5411 hub:
- The stick hangs its firmware if the host resets in the middle of a READ(10), and the hub keeps it powered. It ACKs the SETUP of the first GET_DESCRIPTOR at address 0 and NAKs the data stage forever.
- Port resets, a 10 s ClearPortFeature(PORT_POWER) and a port suspend and resume do not revive it. The hub reports individual port power switching but does not remove VBUS. Only a replug does.
- An attempt took 5 s with upstream's deadline and 0.93 s with this one. With the resume, the keyboard and the CH34X on the same hub enumerated between the stick's attempts instead of after its last.

### Queued control transfers

- **New `tuh_control_xfer_drop(daddr, complete_cb, user_data)`:** removes a queued async control transfer that has not started, without calling its callback, and returns true. The first entry in the pending FIFO with the same `daddr`, `complete_cb` and `user_data` goes, and the others keep their order. It returns false when no entry matches: the transfer is in the slot or has completed.
  - Why: upstream's `tuh_edpt_abort_xfer(daddr, 0)` ends the device's transfer in the slot or, with none there, its oldest queued request. It selects by device, so on a composite device it would end another interface's request.
  - msc.c's `msc_cancel_inflight()` calls it for its ADSC, reset-recovery and GET_MAX_LUN requests when a command times out or the device closes. It then aborts EP0 only when none was dropped and the driver's own control request is out (`control_out`), which is then the one in the slot.
  - msc.c's `msc_get_max_lun_complete_cb()` returns when the device is no longer connected, because upstream fails a removed device's queued requests before the drivers close.
  - The FIFO is rotated once in place: each entry is read and, unless dropped, written back. No buffer.

### Keeping one driver's devices

- **New `tuh_keep_only_driver(driver)`:** the RIA calls it once, with its MSC driver, before it rewrites its own flash. Enumeration and every class driver but MSC reach code in flash, so none of them may run again. There is no way back.
  - It ends any enumeration and empties the deferred-attach queue and the resume.
  - A device with no mounted interface on the driver is torn down as `remove_device_tree()` does: `usbh_device_close()`, which fails its control transfers, in flight and queued; `tuh_umount_cb()`; every driver's close; and `clear_device()`.
  - A hub is torn down too, but nothing downstream of it: the hub passes the drive's traffic on its own, and only the host's polling of the hub stops.
  - A device that keeps an interface on the driver loses its other ones: their drivers' close, and `hcd_edpt_close()` for their endpoints, so the HCD stops polling them. A keyboard with a card reader keeps the card reader.
  - From then on, `usbh_process_event()` drops attach and remove events, and the 1 s re-attach is off. A failing drive's transfers fail through to MSC.

### Event queue

- **`queue_event()`:** `TU_ASSERT` becomes `TU_VERIFY`. The function runs in the USB IRQ, and an assert's log formats and prints with `printf`.
- **Root attach debounce (`hcd_event_handler()`):** a root port attach that the queue drops clears its debounce bit again. Upstream leaves the bit set, and then ignores every later root port event.

## hub.c

Upstream's set-config chain is used as it is. hub.c no longer calls `usbh_driver_set_config_failed()`.

- **Status change bitmap:**
  - `hub_xfer_cb()` builds a 32-bit bitmap from the bytes received. Bit 0 is the hub, and bit N is port N.
  - Upstream requests one whole packet into an 8-byte buffer but still reads only the first byte, so ports 8 and up are never seen. Upstream #4199.
  - `bNbrPorts` is capped at `HUB_PORT_MAX` (31), the most the 32-bit bitmap reports.
- **Port disabled by the hub** (`process_new_status()`): when C_PORT_ENABLE comes with the port connected but not enabled, and a configured device sits on the port, the change is cleared with next state `STATE_CHECK_CONN`. That posts an attach, and usbh tears the device down and enumerates it again. Upstream only clears the change, so the device stays mounted and unreachable.
  - A host disable, such as the ClearPortFeature(PORT_ENABLE) that usbh sends after a failed enumeration, sets no C_PORT_ENABLE (USB 2.0 11.24.2.7.2.2).
  - A hub-side disable during an enumeration, such as a port error from a device that babbles, does set it. The chain then clears it without an attach, because the port has no configured device yet. Without the device check, the attach for that change would start all the attempts again, and a device that fails every attempt would never be left disabled. Linux also re-enumerates on C_PORT_ENABLE only when the port has a device.
  - `hub_port_has_device()` looks for the device with `tuh_mounted()` and `tuh_bus_info_get()` over every address, so usbh needs no new function.
- **Over-current** (`process_new_status()`): upstream only clears the change, and a port that the over-current turned off stays off until the hub is replugged.
  - Port: after C_PORT_OVER_CURRENT is cleared, `STATE_PORT_POWER` sends SET_FEATURE(PORT_POWER) if the over-current has ended and the port is off.
  - Hub: after C_HUB_OVER_CURRENT is cleared, if the over-current has ended, `STATE_HUB_POWER` sends SET_FEATURE(PORT_POWER) to ports 1 to bNbrPorts in turn. Each step takes the next port from the previous request's wIndex.
  - Either way, an over-current that persists waits for its next change, which comes when it ends.
  - A step of the hub walk that fails goes on to the next port, so one failed request does not leave the remaining ports off.
- **`hub_port_get_status()`:** the status goes to the caller's buffer when the caller passes one, for a port as well as for the hub. Upstream always uses the hub's `ctrl_buf` for a port, which the status chain reads after its clears. usbh's enumeration passes its own buffer, see "Hub port status" under usbh.c.
- **Status poll recovery:** the comment drops "This does not repair the status endpoint itself." usbh.c clears a halted status endpoint. Restore the sentence if `edpt_clear_halt()` goes.
- **Placement:** the feature and status requests, init, open, close, the set-config chain, `hub_edpt_status_xfer()`, `hub_xfer_cb()` and `process_new_status()` are `HOST_IN_FLASH_FUNC`.

## cdc_host.c

- **`ch34x_process_set_config()`:** a CH34X with chip version below 0x30 fails set_config through `TU_VERIFY`, which logs nothing. `cdch_process_set_config()` then fails set_config, as below. Upstream breaks out with no transfer queued, so set_config never completes, which is a strand.
- **`set_config_complete()`, failure:** calls `usbh_driver_set_config_failed()`, so usbh retries the enumeration or fails it. Upstream completes set_config, and the device stays mounted without that serial port until it is replugged. A single failed vendor setup request, such as the FTDI SIO reset, is enough. A CH34X below version 0x30 fails every attempt.
- **Bulk OUT:** `cdch_xfer_cb()` sends a FAILED or STALLED OUT transfer again, from the first byte the device did not acknowledge. Upstream returns on any result but SUCCESS. The bytes are lost after `tuh_cdc_write()` has reported them written, and the rest of the FIFO waits for the next write.
  - `tx_len` holds the length of the transfer in flight. A transfer from the FIFO starts only in `cdch_write_xfer()`, which records `tx_len`. `tuh_cdc_write_flush()` and `cdch_xfer_cb()` call it. The resend in `cdch_xfer_cb()` restarts the unsent tail itself and lowers `tx_len`. A ZLP sets it to 0.
  - `tuh_cdc_write()` only fills the FIFO, with `tu_fifo_write_n()`. Upstream's `tu_edpt_stream_write()` also starts a transfer once the FIFO holds a packet, and does not pass that transfer's length back. vcp.c flushes after every write.
  - A resend is safe. The HCD gives back the toggles of packets it did not send, and the device drops a repeated packet by its toggle.
  - STALLED is handled like FAILED, because usbh clears the halt before it reports STALLED.
- **Bulk IN:** `cdch_xfer_cb()` keeps the bytes received and re-arms on every result. Upstream does neither after a failure, so input stops until the device is replugged.
  - A device that stops answering keeps failing transfers until usbh re-enumerates it after 1 s of failures.
- **CDC ACM line requests:** `acm_set_line_coding()` and `acm_set_control_line_state()` always send, as Linux does. Upstream sends neither when the ACM functional descriptor leaves the line-request bit of bmCapabilities clear, and the call fails. Some devices leave the bit clear and accept the requests anyway. A device without them answers with a STALL, which vcp.c counts as success.
  - `acm_open()` does not store bmCapabilities, and the driver union has no `acm` member, because nothing reads them. The walk still skips the functional descriptors.
- **Placement:** `get_idx_by_ep_addr()`, `tuh_cdc_write()`, `cdch_write_xfer()`, `tuh_cdc_write_flush()`, `tuh_cdc_read()` and `cdch_xfer_cb()` are `HOST_IN_RAM_FUNC`.

## hid_host.c

`get_hid_itf()`, `get_hid_epbuf()`, `get_idx_by_epaddr()`, `tuh_hid_receive_report()` and `hidh_xfer_cb()` are `HOST_IN_RAM_FUNC`. Nothing else differs.

## midi_host.c

- **`midih_xfer_cb()`:** a FAILED or STALLED OUT transfer is sent again from the first byte the device did not acknowledge, as in cdc_host.c. Upstream treats every result as a completion, so the packets of a failed transfer are lost, which can leave a note stuck on.
  - `tx_len` holds the length of the transfer in flight. A transfer from the FIFO starts only in `midih_write_xfer()`, which records `tx_len`. `tuh_midi_write_flush()` and `midih_xfer_cb()` call it. The resend in `midih_xfer_cb()` restarts the unsent tail itself and lowers `tx_len`. A ZLP sets it to 0.
  - `tuh_midi_packet_write_n()` and the stream API only fill the FIFO, with `tu_fifo_write_n()`, for the reason given under cdc_host.c. mid.c flushes every interface it wrote to.
- **`midih_open()`:**
  - Clears the framer state (`rx_sysex`, `rx_run_len[]`) on every open, next to upstream's clear of the cable counts.
  - The class-specific endpoint descriptor is optional. bNumEmbMIDIJack is read only from a CS_ENDPOINT descriptor long enough to hold it, and defaults to 1. Upstream fails the open when the endpoint is the last descriptor, and otherwise reads whatever descriptor comes next, if it is long enough, and skips it.
- **`midih_set_config()`:** an unknown interface completes through `usbh_driver_set_config_complete()`, and enumeration moves on. Upstream asserts and returns with set_config incomplete.
- **`tuh_midi_itf_get_info()`:** checks `idx` against `CFG_TUH_MIDI` before indexing.
- **New `tuh_midi_frame(idx, pkt, out)`:** turns one 4-byte USB-MIDI event packet into up to 3 MIDI 1.0 wire bytes and returns how many it wrote.
  - It tracks running status (`rx_run_len[]`) and sysex (`rx_sysex`) per cable.
  - Real-time bytes pass through inside a sysex. System Reset (0xFF) clears that cable's state.
  - CIN 0 and 1, and cables at or beyond `rx_cable_count`, give 0 bytes.
  - Byte counts come from the status byte, not the CIN.
  - It lives in this file because it keeps its state in the driver's per-interface struct. `src/host/pico/ria/usb/mid.c` calls it.
- **Placement:** `get_idx_by_ep_addr()`, `midih_write_xfer()`, `midih_xfer_cb()`, `tuh_midi_write_flush()`, `tuh_midi_packet_read_n()`, `tuh_midi_packet_write_n()` and `tuh_midi_frame()` are `HOST_IN_RAM_FUNC`.

## tusb_fifo.c

TinyUSB turns on FIFO mutexes for any MCU with more than one core (`OSAL_MUTEX_REQUIRED` in `osal/osal.h`), and the queue the USB interrupt writes is a FIFO. On the RIA, TinyUSB runs only on core 0, so this copy's `ff_lock()` and `ff_unlock()` are empty. With them the interrupt held a mutex call that never ran but ended in the SDK's `best_effort_wfe_or_timeout()`, which is in flash.

`tu_fifo_config()` is `HOST_IN_FLASH_FUNC`.

## RIA config: src/host/pico/ria/tusb_config.h

The RIA runs from flash. `ria.cmake` puts usbh.c, hub.c, tusb_fifo.c, hcd_rp2350.c, rp2350_usb.c and upstream `tusb.c` in RAM whole, so the main loop's USB work and the interrupt never wait on flash, and USB keeps serving the drive while the RIA rewrites its flash. Their enumeration, attach, set-config and init functions stay in flash: `HOST_IN_FLASH_FUNC` in the copies, and `RIA_FLASH_SECTIONS` in `ria.cmake` for `tusb.c`. The data paths of cdc_host.c, midi_host.c and hid_host.c are `HOST_IN_RAM_FUNC`.

This file is the RIA's own config, not a copy.

- **`CFG_TUSB_DEBUG_BREAKPOINT`** is an empty function, so a failed assert never executes BKPT. Upstream's breakpoint fires whenever DHCSR.C_DEBUGEN is set. Any OpenOCD session sets that bit, and it stays set until a REBOOT, so a failed assert would halt core 0 on a board that was only being read.
- **Log format strings:** at levels 2 and 3, each one goes in `.flashdata.tusb_log`, in flash. Level 1 strings (asserts) stay with their file's other rodata: in RAM for the files above, in flash for the rest.
- **`TU_MESS_FAILED`** prints the file name and line number. That costs one RAM literal per file instead of one `__func__` string per function.
- **Limits:**
  - `CFG_TUH_DEVICE_MAX` is 16, `CFG_TUH_HUB` is 5, and `CFG_TUH_ENUMERATION_BUFSIZE` is 1024.
  - `CFG_TUH_HID` is 8, `CFG_TUH_CDC` is 4 with the FTDI, CP210X, CH34X and PL2303 drivers on, and `CFG_TUH_MIDI` is 4.
  - `CFG_TUH_MSC` is 0 because the RIA has its own MSC driver.
  - `CFG_TUH_MIDI_STREAM_API` is 0.
- **`CFG_TUH_TASK_QUEUE_SZ`** is 64 (upstream 16), more than all producers can have in flight at once. A dropped completion leaves its endpoint busy and claimed for good, and a dropped hub attach leaves that hub unarmed. It also lets usbh's control watchdog wait out up to 64 queued events, instead of 16, before it fires under sustained traffic.
- **`CFG_TUH_ENUM_ATTEMPT_MAX`** is not set. Upstream's default (2) applies.

## Upstream now does

Dropped in the re-sync to `2d09fd9b`, because upstream does it. Do not re-add these.

| Dropped from | Change | Upstream |
|---|---|---|
| hcd_rp2350.c | Every transfer on EPX, slots unused | 2c6024c89, ef1286f17 |
| hcd_rp2350.c | Interrupt endpoints scheduled in software | `EPSTATE_WAITING`, `sof_service()`. One packet per poll. |
| hcd_rp2350.c | A NAK stop restarts from buffer 0 | 964943eec |
| hcd_rp2350.c | Third RX timeout in a row fails the transfer | 342c1416e |
| hcd_rp2350.c | Hold until SOF after every STOP | An abort waits for the transaction to end before STOP_TRANS (91f9433cf, 0bb9c092b). EPX is held by time after an RX timeout (b3bc03648). |
| hcd_rp2350.c | Failure reported at the SOF (FAILING state) | Reported at the STOP, unsent toggles given back (522a7da4b) |
| hcd_rp2350.c | DATA_SEQ only clears the latch | Stop, give back, restart, 3 times, then FAILED (9000f89d1) |
| hcd_rp2350.c | Dispatch through one starter, current entry checked last | `epx_must_queue()`, `epx_queued()`, `epx_next_pending()` |
| hcd_rp2350.c | `hcd_edpt_close()` | 8ca10714f, 0bb9c092b |
| hcd_rp2350.c | `hcd_edpt_clear_stall()`; `hcd_edpt_abort_xfer()` false when idle | Upstream's functions |
| hcd_rp2350.c | `EPSTATE_WAITING` / `EPSTATE_FAILING` aliases, `int_interval_ms[]`, `int_due_us[]` | `rp2040_usb.h` has `EPSTATE_WAITING`, `interval`, `last_poll` |
| hcd_rp2350.c, rp2350_usb.c | RP2040, errata and device code removed | Left in, compiled out |
| rp2350_usb.c | Host interrupt transfers single-buffered | Upstream tests `transfer_type` |
| rp2350_usb.c | Short packet on a double-buffered IN without `STOP_TRANS` | Upstream's branch, with the STOP |
| usbh.c | No free address, oversized configuration descriptor and a failed descriptor parse fail the enumeration | b6c2d8655 |
| usbh.c | Failed enumeration closes the class drivers and disables the hub port (`enum_teardown()`, `enum_end()`) | b6c2d8655: `close_class_drivers()`, `enum_failed()`, `enum_hub_port_disable_send()` |
| usbh.c | Late request of a torn-down enumeration dropped | `enum_gen`, `enum_gen_is_stale()` (54e9f8a09, f7edb6349) |
| usbh.c | `remove_device_tree()` closes dev0 before its hub; `usbh_device_close()` clears `connected` first | a3220c47e: `removing` flag, and every control transfer of the device fails before its drivers close |
| usbh.c | Root port re-post removed | Upstream's re-post (`USBH_ENUM_ROOT_RETRY_MAX`) is left in place |
| usbh.c | An abort with nothing to abort leaves the endpoint busy | 19597d5aa (PR #4459) |
| hub.c | `hub_open()` address guard | 8ecdbc7bb |
| hub.c | Status endpoint request length | One whole packet into an 8-byte buffer (858eda80c, f3c602ad5) |
| hub.c | GET_HUB_DESCRIPTOR wValue 0x2900 | 88d7cd5f3 |
| hub.c | Set-config chain failures fail the enumeration; port power chain end test | cb28878b2, b6c2d8655: `config_complete()`, `config_power_next_port()`. Every path completes set_config. |
| cdc_host.c | Two-stage line coding reports FAILED when stage 2 cannot start | 2ce432379 |
| midi_host.c | `midih_open()` clears the cable counts | 72d8f7fb2 |
| midi_host.c | Descriptor walks stop on bLength below 2 | 99d9c1b12, in `tu_desc_in_bounds()` |

Where upstream's way differs from what this copy did:

- **Hub set-config:** a failed GET_HUB_DESCRIPTOR, SET_PORT_POWER or status-endpoint arm completes set_config instead of retrying the enumeration. A hub whose descriptor read failed stays configured and serves no port until it is replugged.
- **Failed hub child:** the enumeration slot is held until the hub answers ClearPortFeature(PORT_ENABLE).
- **`tuh_control_xfer()`** never starts a request itself. It queues, and the usbh task starts it.
- **`tuh_connected()`** is false for a device being removed, and usbh refuses its transfers.
- **Interrupt transfers** longer than one packet take one interval per packet.

## Unverified on hardware

Open checks. Upstream's way differs from the measurements or from what ran on the rig before, and the case has not been run on this base.

- **EP0 abort and device close:** `epx_retire()` writes the STOP at once, with no hold. usbh's control timeout aborts EP0 while the device NAKs. Test: the stick that NAKs forever.
- **Failure reported at the STOP:** an IN packet that lands after the STOP is lost, and the next one is a DATA_SEQ. An OUT packet ACKed after the STOP is resent with the same PID and dropped by the device. Test: a device that misses three attempts in a row and answers the fourth; an unplug behind the hub during traffic.
- **DATA_SEQ:** upstream stops and restarts, where the measurement says the buffer stays armed. Test: a toggle error on the keyboard and on the FTDI.
- **Short packet `STOP_TRANS`:** upstream writes it and waits. Test: FTDI two-packet reads ending in a short packet.
- **NAK parking inside upstream's NAK handler:** IRQ rate and core 0 load with FTDI, CH34X and a keyboard. The table under "NAK parking" is from the previous copy.
- **A packet before a STALL:** MSC STALL handling.
- **`tuh_edpt_close()`** from msc.c and xin during traffic. Upstream frees a busy entry after its abort has finished.
- **Root port attempts per plug-in:** the HCD's re-resets, the in-place retries and upstream's re-post stack. The total has not been counted.
- **Resume and `enum_hub_armed`** against upstream's port-disable stage and hub.c's `status_seq_active`. Test: the stick that NAKs forever behind the hub, with the keyboard and CH34X on the same hub. The per-attempt time under "Control transfer deadline" is from the previous base.
- **`tusb.c` FIFO write mutex:** upstream `tusb.c` takes the TX stream's FIFO write mutex in `tu_edpt_stream_write_xfer()` and `tu_edpt_stream_write_zlp_if_needed()`. It is taken from the task, not the interrupt. Where the SDK's mutex call lands in the RIA link has not been checked.
- **#4199:** whether upstream considers it closed was not checked. The code at this base still reads one byte of the bitmap.

## Upstream references

Hardware reports describe the silicon.

| Reference | Change here |
|---|---|
| raspberrypi/pico-feedback #394 | Slots go deaf. Upstream now runs every transfer on EPX; no change here. |
| raspberrypi/pico-feedback #387 | Root re-reset through VBUS_DETECT (hcd_rp2350.c). Keep it whatever TinyUSB does. |

TinyUSB, still open at this base: when upstream fixes one, drop the matching change.

| Reference | Change here |
|---|---|
| #3875 | Single-buffered host EP0 (rp2350_usb.c) |
| #4199 | 32-bit hub status bitmap and the `HUB_PORT_MAX` cap (hub.c). Upstream fixed the request length only. |
| Commit 7bc8eec5a | `EPX_YIELD_TO_POLLS` 0 (hcd_rp2350.c). Drop it if upstream yields only on long transfers. |

Fixed upstream, change dropped:

| Reference | Was |
|---|---|
| #4064 | Hub set-config strands (hub.c, usbh.c) |
| #4200, PR #4447 | `hub_open()` address guard (hub.c) |
| PR #4459 | An abort with nothing to abort leaves the endpoint busy (usbh.c) |

## Re-syncing with upstream

`<file>` is a copy's name and `<upstream path>` its upstream file, from the table at the top. hcd_rp2350.c and rp2350_usb.c are named differently from their upstream files.

1. Before moving the submodule, save each copy's patch against the current base:
   `diff -u vendor/tinyusb/src/<upstream path> vendor/tinyusb_rp6502/<file> > <file>.patch`
2. Move `vendor/tinyusb` to the new commit. Read upstream's changes to the eight files and to the headers they use:
   `git -C vendor/tinyusb diff <old>..<new> -- <paths>`
3. For all eight copies, run `cp vendor/tinyusb/src/<upstream path> vendor/tinyusb_rp6502/<file>`, then `patch vendor/tinyusb_rp6502/<file> < <file>.patch`. Resolve any `.rej` by hand. Drop any change that upstream has fixed (see "Upstream references"), and do not re-add anything under "Upstream now does".
4. In hcd_rp2350.c, expect rejects where the patch sits inside upstream's code:
   - the NAK branch of the IRQ handler, `sof_service()`, `epx_next_pending()` and `epx_switch_ep()` (NAK parking);
   - `handle_buf_status_isr()` (the busy test and `EPX_YIELD_TO_POLLS`);
   - the STALL and RX timeout branches (buffer completion first);
   - `edpt_find()`, `hcd_edpt_open()`, `hcd_edpt_xfer()`, `hcd_setup_send()`, `hcd_device_close()` and `hcd_init()` (shared EP0);
   - `hcd_port_reset()`, `hcd_port_connect_status()` and the HOST_CONN_DIS branch (root re-reset).
5. Check what the copies use but do not copy:
   - `rp2040_usb.h`: the `hw_endpoint_t` fields and the `EPSTATE_*` values.
   - `hcd.h` and `usbh_pvt.h`: the HCD and class driver API.
   - Upstream functions the copies call or annotate: `enum_retry()`, `enum_failed()`, `enum_hub_can_disable_port()`, `enum_teardown()`, `close_class_drivers()`, `usbh_device_close()`.
   - The source list of the `tinyusb_host` library. The `HEADER_FILE_ONLY` list in `ria.cmake` names upstream's files and must follow a rename or split upstream. `target_sources` names the copies.
   - `src/host/pico/flash_check.py`: its table of reviewed indirect calls names upstream functions (`control_xfer_cancel_pending`, `usbh_task_loop`) and must follow upstream when it moves those calls.
   - `src/host/pico/ria/usb/msc.c`: its use of `tuh_control_xfer_drop()` and of the EP0 abort depends on what upstream's abort selects.
6. Update the base commit at the top of this file.
7. Build the RIA, the RIA-W and the VGA. Also build the Debug RIA-W, which runs out of memory first.
8. Flash the RIA. Run the bench tests in `tests/hil/pico`: `hil.py usb` (five reboots, the same devices each time), `tput`, `tputquiet` and `audio`.
