"""Read the named weather and hour keyframes from a local GTA IV installation."""

WEATHERS = ("EXTRASUNNY", "SUNNY", "SUNNY_WINDY", "CLOUDY", "RAIN", "DRIZZLE", "FOGGY", "LIGHTNING")
HOURS = {"Midnight": 0, "5AM": 5, "6AM": 6, "7AM": 7, "9AM": 9, "Midday": 12,
         "6PM": 18, "7PM": 19, "8PM": 20, "9PM": 21, "10PM": 22}


def read_timecycle(path):
    keys = {}
    weather = hour = None
    for row in path.read_text(encoding="latin-1").splitlines():
        row = row.strip()
        if row.startswith("//////////"):
            section = row.strip("/ ")
            weather = WEATHERS.index(section) + 1 if section in WEATHERS else None
            hour = None
        elif row.startswith("//"):
            label = row[2:].strip()
            if label in HOURS:
                hour = HOURS[label]
        elif row and weather is not None and hour is not None:
            numbers = [float(value) for value in row.split()]
            if len(numbers) < 25 or (weather, hour) in keys:
                raise ValueError(f"Invalid timecycle row for weather {weather}, hour {hour}")
            keys[(weather, hour)] = (numbers[0:3], numbers[6:9], numbers[12:15], numbers[23], numbers[24])
            hour = None
    if len(keys) != len(WEATHERS) * len(HOURS):
        raise ValueError(f"Incomplete GTA IV timecycle table: {len(keys)} keyframes")
    return keys
