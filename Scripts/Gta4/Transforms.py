"""Transform math in original RAGE coordinates."""
import math


def rotate(vector, quaternion):
    x, y, z = vector
    a, b, c, d = quaternion
    tx = 2 * (b * z - c * y)
    ty = 2 * (c * x - a * z)
    tz = 2 * (a * y - b * x)
    return x + d * tx + b * tz - c * ty, y + d * ty + c * tx - a * tz, z + d * tz + a * ty - b * tx


def wpl_rotation(values):
    length = math.sqrt(sum(v * v for v in values))
    if not length:
        return 0, 0, 0, 1
    # WPL stores the conjugate of the active rotation in RAGE coordinates.
    x, y, z, w = values
    return -x / length, -y / length, -z / length, w / length


def multiply(left, right):
    ax, ay, az, aw = left
    bx, by, bz, bw = right
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)
