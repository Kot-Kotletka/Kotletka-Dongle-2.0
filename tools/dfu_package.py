"""Nordic DFU package (.zip with .bin, .dat and manifest.json) for the open USB bootloader.

The same bytes as `nrfutil pkg generate --debug-mode --application X.bin
--application-version N --hw-version 52 --sd-req 0xB6
--app-boot-validation VALIDATE_GENERATED_CRC`, followed by a fixed member
order and timestamp so that the archive is reproducible. No nrfutil needed.
"""
import hashlib
import io
import json
import zipfile

HW_VERSION = 52
SD_REQ = (0xB6,)      # S140 6.1.1, the SoftDevice under the Valve/Nordic bootloader
FIXED_TIME = (1980, 1, 1, 0, 0, 0)


def varint(value):
    if not 0 <= value <= 0xffffffff:
        raise ValueError('not a uint32')
    out = bytearray()
    while value >= 128:
        out.append((value & 127) | 128)
        value >>= 7
    return bytes(out) + bytes([value])


def uint_field(number, value):
    return varint(number << 3) + varint(value)


def blob_field(number, value):
    return varint(number << 3 | 2) + varint(len(value)) + value


def init_packet(application, version):
    """dfu-cc.proto Packet{Command{op_code INIT, InitCommand}}, unsigned, debug mode."""
    digest = uint_field(1, 3) + blob_field(2, hashlib.sha256(application).digest()[::-1])  # SHA256, nrfutil byte order
    init = (uint_field(1, version) + uint_field(2, HW_VERSION)
            + blob_field(3, b''.join(varint(v) for v in SD_REQ))
            + uint_field(4, 0) + uint_field(5, 0) + uint_field(6, 0)          # APPLICATION, no SD, no BL
            + uint_field(7, len(application)) + blob_field(8, digest)
            + uint_field(9, 1)                                                # is_debug
            + blob_field(10, uint_field(1, 1) + blob_field(2, b'')))          # VALIDATE_GENERATED_CRC
    return blob_field(1, uint_field(1, 1) + blob_field(2, init))


def package(application, stem, version):
    """Return the zip bytes; members: manifest.json, <stem>.bin, <stem>.dat."""
    bin_name, dat_name = stem + '.bin', stem + '.dat'
    manifest = json.dumps({'manifest': {'application': {'bin_file': bin_name, 'dat_file': dat_name}}}, indent=4)
    manifest = manifest.replace('\n', '\r\n')  # as nrfutil 5.2.0 writes it on Windows
    out = io.BytesIO()
    with zipfile.ZipFile(out, 'w', compression=zipfile.ZIP_STORED) as archive:
        for name, data in (('manifest.json', manifest.encode()), (bin_name, application),
                           (dat_name, init_packet(application, version))):
            info = zipfile.ZipInfo(name, FIXED_TIME)
            info.compress_type, info.create_system, info.external_attr = zipfile.ZIP_STORED, 0, 0x81B40000
            archive.writestr(info, data)
    return out.getvalue()
