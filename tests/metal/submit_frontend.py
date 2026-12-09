# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the frontend's production decisions on Linux, replacing its OS/Metal endpoints."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tomllib


def pinned_native_sources(build, out, files):
    project = Path.cwd()
    builder = build / 'metal/builder'
    pin = tomllib.loads(Path('pins/kernel-build.lock.toml').read_text())['builder']['commit']
    lock = subprocess.check_output(['git', '-C', builder, 'show', pin + ':configs/env.lock.json'])
    native = json.loads(lock)['git']['NativeMetal']
    for file in files:
        source = out / file
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_bytes(subprocess.check_output(['git', '-C', builder / native['path'], 'show',
                                                    native['commit'] + ':' + file]))
    spec = importlib.util.spec_from_file_location('metal', 'tools/build-support/metal.py')
    metal = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(metal)
    metal.PROJECT = project
    subprocess.run(['git', 'init', '-q', out], check=True)

    def apply_native(*args):
        if args[args.index('-d') + 1] == metal.METAL:
            subprocess.run(['git', '-C', out, 'apply', *('--include=' + file for file in files), args[-1]],
                           check=True)

    metal.run = apply_native
    metal._apply_patches()


def pinned_frontend(build, out):
    file = 'NativeBridgeMetalFrontend.mm'
    pinned_native_sources(build, out, [file])
    return (out / file).read_text()


def between(source, start, end):
    i = source.index(start)
    return source[i:source.index(end, i)]


def emit(src, out):
    parts = []
    add = parts.append
    add(between(src, 'struct EncodedWork', 'struct FrameAttribution').split('static ')[0])
    add(between(src, 'struct TraceRec', 'static_assert'))
    add(between(src, 'static bool diagOn()', 'static void tracePush('))
    add('static thread_local std::vector<TraceRec> records;')
    add('static void tracePush(const TraceRec &r){ if(traceWanted()) records.push_back(r); }')
    init = between(src, '@implementation NBCommandBuffer', '- (void)dealloc')
    add('void Buffer::create() {')
    add(between(init, 'traceNumber=++gFrameNumber', 'earlyEligible='))
    add('}')
    commit = between(src, '- (void)commit {', '// The runtime\'s half')
    add('void Buffer::commit() { auto &self=*this;')
    add(between(commit, 'self.committed=YES;', 'std::lock_guard').rsplit('{', 1)[0])
    add('}')
    for method in ['waitUntilCompleted', 'waitUntilScheduled']:
        body = between(src, '- (void)' + method + ' {', '\n}')
        add('void Buffer::' + method + '() { auto &self=*this;')
        add(body.split('{', 1)[1] + '\n}')
    completed = between(src, 'static void completed(void *context) {', '[commandBuffer finish];')
    add('void Buffer::complete() { auto *commandBuffer=this; CommitRecord r{}; uint64_t took=1;')
    add(between(completed, 'r.callbackUs=took;', 'if(r.work.passes>0'))
    add('}')
    add(between(src, 'static std::atomic<uint64_t> gAppCommits;', '// dump-cb-now\'s poll'))
    submit = between(src, 'void *context=(__bridge_retained void *)self;', 'if(capture && dumpAtPassEnd())')
    add('bool Buffer::dumpCapture() { auto &self=*this;')
    add(submit.split(';', 1)[1] + 'return capture; }')

    add(between(src, 'class EncodeBatch {', '// The thread signals'))
    add('static thread_local EncodeBatch batch;')
    add('template<class F> void encodeLaterRaw(F &&f) { batch.add(std::forward<F>(f)); }')
    add(between(src, 'template<class F> struct TracedEncodeCall', '// The display hold'))
    encode = between(src, '- (void)bytes:(const void *)bytes length:', '\n- (void)fence:')
    # Keep the async allocation, lambda capture, production wrappers and batch storage.
    # Only the Objective-C result message is mapped to its C++ test endpoint.
    encode = encode.split('what:"setBytes"];return;}', 1)[1]
    add('void Buffer::setBytes(const void *bytes, size_t length) { auto *self=this; unsigned stage=1,index=2;')
    add(encode.replace('[self check:', 'self->check(').replace(' what:"setBytes"]', ')'))
    (out / 'submit_frontend.inc').write_text('\n'.join(parts))


if __name__ == '__main__':
    build, out = map(Path, sys.argv[1:])
    emit(pinned_frontend(build, out), out)
