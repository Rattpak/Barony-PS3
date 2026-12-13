"""Pixel checks for the fixed two-player split comparison at 720p and 1080p."""


def inspect(width, height, pixels):
    if width < 1 or height < 1 or len(pixels) != width * height * 3:
        raise ValueError("invalid RGB capture size")

    def rgb(x, y):
        pos = 3 * (y * width + x)
        return pixels[pos:pos+3]

    # A full-screen quad splits at x/W + y/H = 1. Probe either side of that
    # seam, independent of resolution. A missing triangle covers a continuous
    # black strip on one side while the other still contains the game.
    start, end = height // 8, height * 7 // 8
    if end <= start:
        raise ValueError("invalid RGB capture height")
    sides = []
    for offset in (-.01, .01):
        black = 0
        for y in range(start, end):
            x = int(width * (1 + offset - y / height))
            black += rgb(x, y) == b"\0\0\0"
        sides.append(black / (end - start))
    result = dict(black=sides, labels=[])
    if (width, height) in {(1280, 720), (1920, 1080)}:
        # Default Barbarian HUDs use white XP text on a dark background.
        # The player-color ornament belongs at the opposite end of the bar.
        for y0 in (0, 360):
            white = green = 0
            for y in range(y0 + 6, y0 + 29):
                for x in range(746, 827):
                    r, g, b = rgb((2*x+1)*width//2560, (2*y+1)*height//1440)
                    white += min(r, g, b) > 180
                    green += g > 70 and r < 50 and b < 50
            result["labels"].append(dict(white=white/(23*81), green=green/(23*81)))
    return result


def check(name, width, height, pixels):
    report = inspect(width, height, pixels)
    low, high = sorted(report["black"])
    if high > .85 and high-low > .50:
        raise ValueError(f"{name} has a black triangle across the display {report}")
    for player, label in enumerate(report["labels"], 1):
        if label["white"] < .04 or label["green"] > .04:
            raise ValueError(f"{name} has a damaged player {player} XP label {report}")
    return report
