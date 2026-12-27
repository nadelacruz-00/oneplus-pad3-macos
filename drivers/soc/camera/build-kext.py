#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile Sm8750Camera using the current XNU C++ recipe, without rebuilding a KC.
Arguments: recipe.json pinned-package-directory NativeKextGlue.cpp generated-header-directory output-directory
Run in the same path layout/container as the recipe.
"""
import json
import os
from pathlib import Path
import subprocess
import sys

def build(recipe, package, glue, generated, output):
    record = json.JSONDecoder().raw_decode(Path(recipe).read_text())[0]
    source = Path(__file__).resolve().parent
    package, generated, output = map(lambda p: Path(p).resolve(), (package, generated, output))
    output.mkdir(parents=True, exist_ok=True)
    ccache = '/usr/bin/ccache'
    objects=[]
    for file in (source/'Sm8750Camera.cpp', Path(glue).resolve()):
        obj=output/(file.stem+'.o')
        args=iter(record['arguments']); command=[ccache] if os.access(ccache, os.X_OK) else []
        for arg in args:
            if arg==record['file']: command.append(str(file))
            elif arg=='-o': next(args); command+=['-o',str(obj)]
            elif arg in ('-MF','-MJ','-MT','-MQ'): next(args)
            elif arg=='-Xclang':
                value=next(args)
                if not value.startswith('-W'): command += [arg,value]
            elif arg not in ('-MD','-MMD','-MP','-g') and not arg.startswith('-W'): command.append(arg)
        for include in (source, generated, source.parents[1]/'common/include', package/'Sm8750Power',
                        source.parents[1]/'common/rpmh', source.parents[1]/'common/smmu', source.parents[1]/'common/irq', source.parents[1]/'common/log'):
            command += ['-I',str(include)]
        command += ['-DSM8750_KEXT_NAME="Camera"','-UTARGET_OS_OSX','-DTARGET_OS_OSX=1',
                    '-Wno-c99-designator','-Wno-reorder-init-list','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-missing-designated-field-initializers',
                    '-Wno-deprecated-enum-enum-conversion','-Wno-unnecessary-virtual-specifier',
                    '-Wframe-larger-than=6144','-fstack-usage','-Wno-reorder-init-list']
        result=subprocess.run(command,cwd=record['directory'],capture_output=True,text=True)
        if result.returncode: sys.exit(result.stdout+result.stderr)
        objects.append(str(obj))
    (output/'objects.json').write_text(json.dumps(objects,indent=2)+'\n')
    spec=json.loads((source/'Sm8750Camera.json').read_text());spec['objects']=str(output/'objects.json')
    (output/'Sm8750Camera.json').write_text(json.dumps(spec,indent=2)+'\n')
    print('Sm8750Camera: compiled arm64e objects and KC descriptor')
if __name__=='__main__': build(*sys.argv[1:])
