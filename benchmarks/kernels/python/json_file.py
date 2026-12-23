"""Reads the JSON file on the command line three times."""

import json
import sys

with open(sys.argv[1], encoding="utf-8") as file:
    text = file.read()

for _ in range(3):
    print(len(json.loads(text)))
