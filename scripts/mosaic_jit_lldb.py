# Mosaic Mac-side TXM relay for iOS 26 runner processes.
# Imported by Apple's LLDB after `device process attach`.
import re
import lldb

PAGE_SIZE = 16 * 1024
BRK_MASK = 0xFFE0001F
BRK_OPCODE = 0xD4200000
BRK_PROTOCOL = 0xF00D


def _command(debugger, command):
    response = lldb.SBCommandReturnObject()
    debugger.GetCommandInterpreter().HandleCommand(command, response)
    text = (response.GetOutput() or "") + (response.GetError() or "")
    if not response.Succeeded():
        raise RuntimeError(f"{command}: {text.strip()}")
    return text


def _packet(debugger, body):
    text = _command(debugger, f"process plugin packet send {body}")
    match = re.search(r"^response:\s*(.*)$", text, re.MULTILINE)
    if match is None:
        raise RuntimeError(f"no gdb-remote response for {body!r}: {text.strip()}")
    return match.group(1).strip()




def _resume(debugger, packet="c"):
    response = _packet(debugger, packet)
    print(f"[MosaicJITRelay] resume packet={packet!r} response={response!r}")
    if response.startswith("T"):
        return response
    stop = _packet(debugger, "?")
    print(f"[MosaicJITRelay] stop-query response={stop!r}")
    if not stop.startswith("T"):
        raise RuntimeError(
            f"resume {packet!r} did not produce a stop packet: "
            f"response={response!r} status={stop!r}"
        )
    return stop

def _reg(stop, number):
    match = re.search(rf"(?:^|;){number:02x}:([0-9a-fA-F]{{16}});", stop)
    if match is None:
        raise RuntimeError(f"register {number:02x} missing from stop packet")
    return int.from_bytes(bytes.fromhex(match.group(1)), "little")


def _thread(stop):
    match = re.search(r"(?:^T[0-9a-fA-F]{2}|;)thread:([0-9a-fA-F]+);", stop)
    if match is None:
        raise RuntimeError("thread id missing from stop packet")
    return match.group(1)


def _signal(stop):
    match = re.match(r"T([0-9a-fA-F]{2})", stop)
    return match.group(1) if match else None


def _le64(value):
    return int(value).to_bytes(8, "little", signed=False).hex()


def _write_reg(debugger, number, value, tid):
    response = _packet(debugger, f"P{number:x}={_le64(value)};thread:{tid};")
    if response != "OK":
        raise RuntimeError(f"register write P{number:x} failed: {response!r}")


def _allocate_rx(debugger, length):
    response = _packet(debugger, f"_M{length:x},rx")
    if not response or response.startswith("E"):
        raise RuntimeError(f"RX allocation failed: {response!r}")
    return int(response, 16)


def _write_probe_payload(debugger, address):
    # mov w9,#43 ; mov w0,#42 ; ret. The first byte is already 0x69 so the
    # subsequent TXM prepare packet leaves the instruction unchanged.
    payload = bytes.fromhex("6905805240058052c0035fd6")
    response = _packet(debugger, f"M{address:x},{len(payload):x}:{payload.hex()}")
    if response != "OK":
        raise RuntimeError(f"probe payload write failed: {response!r}")
    verify = _packet(debugger, f"m{address:x},{len(payload):x}")
    if verify.lower() != payload.hex():
        raise RuntimeError(f"probe payload verify failed: {verify!r}")
    print(f"[MosaicJITRelay] wrote probe payload addr=0x{address:x} bytes={len(payload)}")


def _bless(debugger, address, length):
    pages = max(1, (length + PAGE_SIZE - 1) // PAGE_SIZE)
    for index in range(pages):
        page = address + index * PAGE_SIZE
        encoded = page & 0xFFFFFFFFF
        response = _packet(debugger, f"M{encoded:09x},1:69")
        print(
            f"[MosaicJITRelay] bless page={index + 1}/{pages} "
            f"addr=0x{page:x} response={response or '<empty>'}"
        )
        if response.startswith("E"):
            raise RuntimeError(f"TXM bless failed for 0x{page:x}: {response}")


def _continue_unrelated(debugger, stop, tid):
    signal = _signal(stop)
    if signal is None:
        raise RuntimeError("unexpected stop without signal number")
    print(f"[MosaicJITRelay] forwarding unrelated signal 0x{signal} thread={tid}")
    return _resume(debugger, f"vCont;S{signal}:{tid}")


def mosaic_jit_relay(debugger, command, result, internal_dict):
    try:
        pid = int(command.strip(), 0) if command.strip() else 0
    except ValueError:
        result.SetError(f"invalid pid: {command!r}")
        return

    print(f"[MosaicJITRelay] raw relay active pid={pid or '?'}")
    try:
        stop = _resume(debugger)
        while True:
            tid = _thread(stop)
            pc = _reg(stop, 0x20)
            x16 = _reg(stop, 0x10)
            instruction_hex = _packet(debugger, f"m{pc:x},4")
            if len(instruction_hex) != 8:
                raise RuntimeError(
                    f"cannot read instruction at 0x{pc:x}: {instruction_hex!r}"
                )
            instruction = int.from_bytes(bytes.fromhex(instruction_hex), "little")
            immediate = (instruction >> 5) & 0xFFFF
            if (instruction & BRK_MASK) != BRK_OPCODE or immediate != BRK_PROTOCOL:
                signal = _signal(stop)
                if signal == "91":
                    raise RuntimeError(
                        f"target hit EXC_BAD_ACCESS at 0x{pc:x} "
                        f"instruction=0x{instruction:08x}"
                    )
                print(
                    f"[MosaicJITRelay] unrelated stop pc=0x{pc:x} "
                    f"instruction=0x{instruction:08x}"
                )
                stop = _continue_unrelated(debugger, stop, tid)
                continue

            x0 = _reg(stop, 0x00)
            x1 = _reg(stop, 0x01)
            print(
                f"[MosaicJITRelay] brk#0xf00d tid={tid} x16={x16} "
                f"x0=0x{x0:x} x1={x1} pc=0x{pc:x}"
            )
            _write_reg(debugger, 0x20, pc + 4, tid)

            if x16 == 1:
                if x0 == 0 and x1 == 0:
                    stop = _resume(debugger)
                    continue
                if x0 == 0:
                    address = _allocate_rx(debugger, x1)
                    print(f"[MosaicJITRelay] allocated RX page addr=0x{address:x} size={x1}")
                    _write_probe_payload(debugger, address)
                else:
                    address = x0
                _bless(debugger, address, x1)
                _write_reg(debugger, 0x00, address, tid)
                stop = _resume(debugger)
                continue

            if x16 == 0:
                detach_response = _packet(debugger, "D")
                if detach_response != "OK":
                    raise RuntimeError(f"detach failed: {detach_response!r}")
                message = f"JIT relay complete for pid {pid or '?'}"
                print(f"[MosaicJITRelay] {message}")
                result.AppendMessage(message)
                return

            raise RuntimeError(f"unknown Mosaic JIT command x16=0x{x16:x}")
    except Exception as error:
        try:
            _packet(debugger, "D")
        except Exception:
            pass
        result.SetError(str(error))


def __lldb_init_module(debugger, internal_dict):
    debugger.HandleCommand(
        "command script add -f mosaic_jit_lldb.mosaic_jit_relay mosaic-jit-relay"
    )
