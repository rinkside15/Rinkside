"""Make the Linux release archive from Windows (tools/release/package_linux.ps1).

    python tools/release/linux_tar.py <folder> <out.tar.gz> <executable name>...

The archive holds <folder> under its own name. Folders are 755, files 644 and
the named programs 755, all owned by root, so it unpacks the same on every
Linux PC whatever the Windows file system said.
"""

import os
import sys
import tarfile


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__.strip())
        return 2
    folder, out, executables = sys.argv[1], sys.argv[2], set(sys.argv[3:])
    folder = os.path.abspath(folder)
    top = os.path.basename(folder)

    def normal(info: tarfile.TarInfo) -> tarfile.TarInfo:
        info.uid = info.gid = 0
        info.uname = info.gname = "root"
        if info.isdir():
            info.mode = 0o755
        elif os.path.basename(info.name) in executables and os.path.dirname(info.name) == top:
            info.mode = 0o755
        else:
            info.mode = 0o644
        return info

    with tarfile.open(out, "w:gz") as tar:
        tar.add(folder, arcname=top, filter=normal)
    return 0


if __name__ == "__main__":
    sys.exit(main())
