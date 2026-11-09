# Lets `python -m pytest` work from inside strategy/ (how CI runs it) as well
# as from the repo root, by putting the repo root on sys.path.
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
