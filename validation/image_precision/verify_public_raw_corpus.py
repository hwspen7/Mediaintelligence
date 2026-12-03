"""Pin real camera RAW input, rights and container metadata before decode acceptance."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
from urllib.parse import urlsplit
from urllib.request import urlopen


def require(condition, message):
    if not condition:
        raise ValueError(message)


def tiff_tags(data, offset, order):
    require(8 <= offset <= len(data) - 2, "IFD offset out of bounds")
    count = struct.unpack_from(order + "H", data, offset)[0]
    require(count <= 256 and offset + 2 + 12 * count + 4 <= len(data), "IFD count out of bounds")
    tags = {}
    for index in range(count):
        tag, kind, quantity, value = struct.unpack_from(order + "HHII", data, offset + 2 + index * 12)
        require(tag not in tags, "Duplicate TIFF tag")
        tags[tag] = (kind, quantity, value, data[offset + 2 + index * 12 + 8:offset + 2 + index * 12 + 12])
    return tags


def scalar(tags, number, order, kind):
    actual, count, value, inline = tags[number]
    require(actual == kind and count == 1, "Unexpected TIFF scalar tag")
    return struct.unpack(order + "H", inline[:2])[0] if kind == 3 else value


def validate(data, sample):
    require(len(data) == sample["size"], "RAW size differs from pinned source")
    digest = hashlib.sha256(data).hexdigest()
    require(digest == sample["sha256"], "RAW digest differs from pinned source")
    require(data[:2] in (b"II", b"MM"), "Invalid TIFF byte order")
    order = "<" if data[:2] == b"II" else ">"
    require(struct.unpack_from(order + "H", data, 2)[0] == 42, "Invalid TIFF magic")
    root = tiff_tags(data, struct.unpack_from(order + "I", data, 4)[0], order)
    require([scalar(root, 256, order, 4), scalar(root, 257, order, 4)] == sample["preview"],
            "DNG preview dimensions changed")
    require(scalar(root, 274, order, 3) == sample["orientation"], "DNG orientation changed")
    require(root[50706][0:2] == (1, 4) and list(root[50706][3]) == sample["dng_version"],
            "DNG version changed")
    sensor = tiff_tags(data, scalar(root, 330, order, 4), order)
    require([scalar(sensor, 256, order, 4), scalar(sensor, 257, order, 4)] == sample["raw_sensor"],
            "RAW mosaic dimensions changed")
    require(33421 in sensor and 33422 in sensor, "No RAW CFA tags")
    return {"sha256": digest, "preview": sample["preview"], "raw_sensor": sample["raw_sensor"],
            "orientation": sample["orientation"], "container": "DNG/TIFF", "decode_accepted": False}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--manifest", type=Path, default=Path("datasets/reference_corpora/raw-media.json"))
    parser.add_argument("--cached", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"] == 1 and manifest["license"] == "CC-BY-4.0", "Invalid RAW corpus manifest")
    results = []
    for sample in manifest["samples"]:
        url = sample["url"]
        parsed = urlsplit(url)
        require(parsed.scheme == "https" and parsed.hostname == "raw.githubusercontent.com" and
                manifest["source_commit"] in parsed.path and parsed.path.endswith("/" + sample["name"]),
                "RAW URL is not pinned to the expected source")
        if args.cached:
            require(args.cached.stat().st_size <= sample["size"], "Cached RAW exceeds source size")
            data = args.cached.read_bytes()
        else:
            with urlopen(url, timeout=30) as response:
                data = response.read(sample["size"] + 1)
        results.append({"name": sample["name"], **validate(data, sample)})
    report = {"source": manifest["source"], "commit": manifest["source_commit"],
              "attribution": manifest["attribution"], "license": manifest["license"], "samples": results}
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
