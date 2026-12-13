import os
import subprocess
import re

Import("env")
print("Pre build script")

# Reads the current git tag of the repo and returns the version number 
# elements
# In case there are changes since the last tag, the dirty flag is set
# In case the git tag does not match the x.y.z format, 0.0.0 is used as fallback
def git_version():
    def _minimal_ext_cmd(cmd):
        # construct minimal environment
        env = {}
        for k in ['SYSTEMROOT', 'PATH']:
            v = os.environ.get(k)
            if v is not None:
                env[k] = v
        # LANGUAGE is used on win32
        env['LANGUAGE'] = 'C'
        env['LANG'] = 'C'
        env['LC_ALL'] = 'C'
        out = subprocess.Popen(cmd, stdout = subprocess.PIPE, env=env, shell=True).communicate()[0]
        return out

    fw_maj = "0"
    fw_min = "0"
    fw_patch = "0"
    fw_suffix = ""

    try:
        out = _minimal_ext_cmd("git describe --tags")
        version_string = out.strip().decode('ascii')
        print(version_string)

        # Accept both release tag conventions and git describe suffixes.
        match = re.fullmatch(
            r"v?(\d{1,3})\.(\d{1,3})(?:\.(\d{1,3}))?(?:-([A-Za-z0-9.+-]+))?",
            version_string,
        )
        if match:
            parts = [int(part or 0) for part in match.groups()[:3]]
            if max(parts) <= 255:
                fw_maj, fw_min, fw_patch = map(str, parts)
                fw_suffix = (match.group(4) or "")[:16]
    except OSError:
        pass

    return fw_maj, fw_min, fw_patch, fw_suffix

fw_maj, fw_min, fw_patch, fw_suffix = git_version()
print("GIT Version: " + fw_maj + "." + fw_min + "." + fw_patch + "-" + fw_suffix)

with open("src/ayab/version.h", "w") as text_file:
    text_file.write("constexpr uint8_t FW_VERSION_MAJ = {0}U;\n".format(fw_maj))
    text_file.write("constexpr uint8_t FW_VERSION_MIN = {0}U;\n".format(fw_min))
    text_file.write("constexpr uint8_t FW_VERSION_PATCH = {0}U;\n".format(fw_patch))
    text_file.write("constexpr char  FW_VERSION_SUFFIX[] = \"{0}\";\n".format(fw_suffix))
