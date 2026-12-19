#!/usr/bin/env python3

"""
Forge the MediaTek cert2 appended to the dtbo so an open source unsigned
dtbo image passes LK's img_auth check without the original signing key.

This was ported from liblk's cert handling (R0rt1z2's lkpatcher cert_bypass) with some differences:
    - Liblk is written for LK images so it hashes an LK image's MediaTek header
      whereas this port hashes the dtbo's own dt_table header and body
    - The DER operations were reimplemented to work without external dependencies
    - Only kept "wrap" forging mode but this can potentially be expanded with
      the "override" mode from liblk

Original codebase: https://github.com/R0rt1z2/liblk
"""

import argparse
import struct
from hashlib import sha256

# Cert2 indexes: Taken from liblk
IMAGE_HASH_ALIGNMENT = 16
IMAGE_HASH_INDEX = 10
HEADER_HASH_INDEX = 14

MTK_HEADER_SIZE = 0x200         # MediaTek image header preceding each cert
MTK_DSIZE_LOW_OFFSET = 0x04     # u32 LE: Low word of cert payload size
MTK_DSIZE_HIGH_OFFSET = 0x48    # u32 LE: High word of cert payload size
DT_HEADER_SIZE = 0x20           # dt_table header hashed as the "header"


def _encode_der_length(length: int) -> bytes:
    """Encode a length using DER's definite-length rules."""
    if length < 0x80:
        return bytes([length])
    body = length.to_bytes((length.bit_length() + 7) // 8, 'big')
    return bytes([0x80 | len(body)]) + body


def _encode_der_bit_string(content: bytes) -> bytes:
    """Encode content as a DER BIT STRING with zero unused bits."""
    body = b'\x00' + content  # leading octet = count of unused bits (none)
    return b'\x03' + _encode_der_length(len(body)) + body


class Tlv:
    """One DER element (tag-length-value) located within a buffer."""

    def __init__(self, buffer: bytes, offset: int):
        self.tag = buffer[offset]

        length = buffer[offset + 1]
        header_length = 2
        if length & 0x80:
            length_octets = length & 0x7F
            length = int.from_bytes(
                buffer[offset + 2:offset + 2 + length_octets], 'big')
            header_length += length_octets

        self.content_start = offset + header_length
        self.content_length = length
        self.end = self.content_start + length


def _parse_der_elements(buffer: bytes, start: int, end: int):
    """Parse the DER elements packed between start and end into a list."""
    elements = []
    offset = start
    while offset < end:
        element = Tlv(buffer, offset)
        elements.append(element)
        offset = element.end
    return elements


def parse_cert2_fields(der: bytes):
    """Elements of cert2's inner SEQUENCE which hold the (OID, hash) pairs."""
    outer = _parse_der_elements(der, 0, len(der))[0]
    inner = _parse_der_elements(der, outer.content_start, outer.end)[0]
    return _parse_der_elements(der, inner.content_start, inner.end)


def replace_cert2_hashes(der: bytes, header_hash: bytes, image_hash: bytes) -> bytes:
    """Copy of cert2 with its header/image hash fields overwritten in place."""
    fields = parse_cert2_fields(der)
    out = bytearray(der)
    for index, digest in ((IMAGE_HASH_INDEX, image_hash), (HEADER_HASH_INDEX, header_hash)):
        field = fields[index]
        if field.tag != 0x03 or field.content_length != len(digest) + 1:
            raise ValueError('cert2 field %d is not a %d-byte BIT STRING' % (index, len(digest)))
        start = field.content_start + 1         # +1 skips the BIT STRING's leading unused-bits octet
        out[start:start + len(digest)] = digest
    return bytes(out)


def build_wrap(der: bytes, header_hash: bytes, image_hash: bytes) -> bytes:
    """Original cert as a BIT STRING then a copy carrying our hashes."""
    return (_encode_der_bit_string(der) + replace_cert2_hashes(der, header_hash, image_hash))


def compute_dtbo_hashes(dtbo: bytes):
    """Return (header_hash, image_hash) as the bootloader derives them."""
    total_size = struct.unpack_from('>I', dtbo, 4)[0]  # dt_table is big-endian
    if not 0 < total_size <= len(dtbo):
        raise ValueError('bad dt_table total_size %#x (file %#x)' % (total_size, len(dtbo)))

    body = dtbo[DT_HEADER_SIZE:total_size]
    body += b'\x00' * ((-len(body)) % IMAGE_HASH_ALIGNMENT)

    header_hash = sha256(dtbo[:DT_HEADER_SIZE]).digest()
    image_hash = sha256(body).digest()
    return header_hash, image_hash


def forge_cert2_block(block, header_hash, image_hash, alignment):
    """Rebuild a cert2 block with forged hash-carrying DER."""
    dsize = struct.unpack_from('<I', block, MTK_DSIZE_LOW_OFFSET)[0]
    header = bytearray(block[:MTK_HEADER_SIZE])
    der = block[MTK_HEADER_SIZE:MTK_HEADER_SIZE + dsize]

    # Point the header's payload-size field at the forged length
    forged = build_wrap(der, header_hash, image_hash)
    struct.pack_into('<I', header, MTK_DSIZE_LOW_OFFSET, len(forged) & 0xFFFFFFFF)
    struct.pack_into('<I', header, MTK_DSIZE_HIGH_OFFSET, len(forged) >> 32)

    out = bytes(header) + forged
    out += b'\x00' * ((-len(out)) % alignment)  # Pad to the block alignment
    return out


def main():
    ap = argparse.ArgumentParser(description='Forge a dtbo cert2 block')
    ap.add_argument('--dtbo', required=True, help='freshly built dtbo (read)')
    ap.add_argument('--cert2', required=True, help='stock cert2 block in')
    ap.add_argument('--output', required=True, help='forged cert2 block')
    ap.add_argument('--alignment', type=int, default=16)
    args = ap.parse_args()

    dtbo = open(args.dtbo, 'rb').read()
    block = open(args.cert2, 'rb').read()
    header_hash, image_hash = compute_dtbo_hashes(dtbo)
    forged = forge_cert2_block(block, header_hash, image_hash, args.alignment)
    with open(args.output, 'wb') as f:
        f.write(forged)


if __name__ == '__main__':
    main()
