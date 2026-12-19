"""Small, reproducible fragments shared by the CLI tests and measurements."""
from itertools import permutations


def fragments(count):
    # With -fragment 0 the first possible split is at byte 64. Pick three
    # distinct nonzero bytes and 61 zeros. The second zero is a miss because
    # the first byte follows the initial context zero. Precompute the
    # affine effect of the zeros on the rolling hash modulo 2**32.
    multiplier = pow(314159265, 59, 2**32)
    bias = 0
    for _ in range(59):
        bias = ((bias + 1) * 314159265) & 0xffffffff
    result = []
    for i, j, k in permutations(range(1, 256), 3):
        h = ((i + 1) * 271828182 + j + 1) * 271828182
        h = (h + k + 1) * 271828182
        h = ((h + 1) * 314159265 + 1) * 271828182
        if ((h * multiplier + bias) & 0xffffffff) < 1 << 22:
            result.append(bytes([i, j, k]) + bytes(61))
            if len(result) == count:
                return result
    raise ValueError("not enough fragments")
