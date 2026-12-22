# CalcStudio for Oracle EPM (NotePadLX)

A C++/Qt rewrite of [CalcStudio for Oracle EPM](https://github.com/rlorenzoni/CalcStudioEPM) 0.15.5 by Rafael Lorenzoni (GNU GPL v3).
An independent project, not an Oracle product.

It pulls the Calculation Manager rules of Oracle EPM Cloud (Planning) into files, and deploys and runs them. Upstream's README describes
all features; the menu, the windows and the files are the same here. The settings are in `plugins/config/CalcStudioEPM` of NotePadLX's
settings folder.

What is different on Linux:

- **Passwords** are encrypted with a random key in the desktop's keyring (GNOME Keyring, KWallet). Without a keyring the key is in
  `secret.key`, a file that only you can read. Windows encrypts them for a Windows account, so a `connections.json` from there has no
  usable passwords: use *Configure EPM Connection > Export…* on Windows with an encryption key, and *Import…* here.
- **Updates** come through Plugins Admin; the plugin itself never asks GitHub.
- The log is `CalcStudioEPM.log` in the settings folder (upstream: the temporary folder).
- The tables in *Configure…* have *Add row* and *Remove row* buttons.
