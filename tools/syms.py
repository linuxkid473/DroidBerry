#!/usr/bin/env python3
"""syms.py ELF: lists needed libraries, imports and exports."""
import sys,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from need import info
n,i,e=info(sys.argv[1]); print('NEEDED',*n); print('IMPORTS',len(i),*sorted(i)); print('EXPORTS',len(e),*sorted(e))
