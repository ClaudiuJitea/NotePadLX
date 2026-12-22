# Runs the tests of this folder in NotePadLX (the pythonScript test of tests/tst_ports.cpp does): the result is a line
# in the console and, with the failures, in the file named by NPLX_PYTHONSCRIPT_RESULT.
import os
import sys
import unittest
from Npp import console

here = os.path.dirname(os.path.abspath(__file__))
suite = unittest.TestLoader().discover(here, pattern=os.environ.get('NPLX_PYTHONSCRIPT_TESTS', 'test_*.py'))
result = unittest.TestResult()
suite.run(result)
lines = ['TEST: %s\n%s' % (t, e) for t, e in result.errors + result.failures]
lines.append('run %d, errors %d, failures %d, skipped %d' % (result.testsRun, len(result.errors), len(result.failures), len(result.skipped)))
console.write(lines[-1] + '\n')
if name := os.environ.get('NPLX_PYTHONSCRIPT_RESULT'):
	with open(name + '.new', 'w', encoding='utf-8', errors='replace') as f:
		f.write('\n'.join(lines))
	os.replace(name + '.new', name)
