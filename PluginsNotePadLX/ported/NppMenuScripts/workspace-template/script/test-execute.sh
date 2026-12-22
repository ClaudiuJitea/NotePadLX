#!/bin/sh
# NPLX: the shell version of upstream's test-execute.bat
echo "Shell command execution example"
echo "Environment values passed by NppMenuScripts:"
env | grep '^NMS_' | sort
echo
