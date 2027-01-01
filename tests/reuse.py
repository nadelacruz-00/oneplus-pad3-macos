# SPDX-License-Identifier: BSD-2-Clause-Patent
"""For the tests that load the tree's scripts hundreds of times."""
import builtins
import functools
import pickle
import tomllib


def scripts_and_toml():
    """Compile each script and parse each TOML file once per process. Both follow from the text alone, so a test sees what it
    would see without this."""
    compile_any, parse = compile, tomllib.loads
    compiled = functools.cache(compile)
    parsed = functools.cache(lambda text: pickle.dumps(parse(text)))

    def compile_once(source, filename, mode, *flags, **options):
        return (compile_any if flags or options else compiled)(source, filename, mode, *flags, **options)

    builtins.compile, tomllib.loads = compile_once, lambda text: pickle.loads(parsed(text))
