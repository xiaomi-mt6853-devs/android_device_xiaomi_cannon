#!/usr/bin/env python

import argparse
import struct
from os import stat


def trim_to_total_size(dtbo_file):
    """Strip mkdtboimg's page padding so the certs follow the dt_table."""
    with open(dtbo_file, 'rb') as f:
        magic, total_size = struct.unpack('>II', f.read(8))
    if magic != 0xd7b7ab1e:
        raise ValueError('not a dt_table image (magic %#x)' % magic)
    if total_size < stat(dtbo_file).st_size:
        with open(dtbo_file, 'r+b') as f:
            f.truncate(total_size)


def padding_file(input_file, align_num):
    """Fill 0 to make input_file's size a multiple of align_num."""
    filesize = stat(input_file).st_size
    file1 = open(input_file, 'ab+')
    padding = filesize % align_num
    if padding != 0:
        padding = align_num - padding
        for _ in range(padding):
            file1.write(b"\x00")
    file1.close()


def append_file(img_file, cert_file, alignment):
    """Append provided cert_file to the end of target img_file."""
    padding_file(img_file, alignment)
    file1 = open(img_file, 'ab+')
    file2 = open(cert_file, 'rb')
    file1.write(file2.read())
    file1.close()
    file2.close()


def main():
    parser = argparse.ArgumentParser(description='Sign an image with provided der certs')
    parser.add_argument('--alignment', type=int, help='Alignment for calculating padding')
    parser.add_argument('--cert1', type=str, help='Certificate - cert1.der')
    parser.add_argument('--cert2', type=str, help='Certificate - cert2.der')
    parser.add_argument('--dtbo', type=str, help='Path to the DTBO img')
    args = parser.parse_args()

    trim_to_total_size(args.dtbo)
    append_file(args.dtbo, args.cert1, args.alignment)
    append_file(args.dtbo, args.cert2, args.alignment)


if __name__ == '__main__':
    main()
