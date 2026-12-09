# SPDX-License-Identifier: MIT
"""Compile the actual changed expressions from the nested board patch into the Rust host test."""
from pathlib import Path
import sys

outer = Path(sys.argv[1]).read_text().splitlines()
# The builder patch creates the runtime patch, before its build script registration.
inner = [line[1:] for line in outer if line.startswith("+") and not line.startswith("+++")]
post = "\n".join(line[1:] for line in inner if line.startswith((" ", "+")) and not line.startswith("+++"))

def section(start, end):
    at = post.index(start)
    return post[at:post.index(end, at) + len(end)]

# Extract the whole loop prelude, including any binding that could shadow the batch range.
take = "\n".join(section("let mut infos: Vec<vk::SubmitInfo>", "let (waits, stages)").splitlines()[1:-1])
def block(start):
    at = post.index(start)
    depth = 0
    for pos in range(post.index("{", at), len(post)):
        depth += (post[pos] == "{") - (post[pos] == "}")
        if depth == 0:
            return post[at:pos + 1]
    raise ValueError(start)

finish = block("match (single, folded) {")
links = block("pub(crate) fn diagnostic_links(")
assert ".command_buffers(commands)" in post
assert "work.iter().chain(&finale)" in post
print("""
type Hook = extern "C" fn(u32, u64, u64, u64);
static DIAGNOSTIC_HOOK: std::sync::OnceLock<Hook> = std::sync::OnceLock::new();
""", links, """
use std::ops::Range;
fn infos<'a>(work: &'a [u64], cuts: &[usize], second: &'a [u64], folded: bool,
             range: Range<usize>) -> (Vec<&'a [u64]>, Range<usize>) {
    let (start, end) = (range.start, range.end);
    let mut work_timelines = vec![(); cuts.len() + 1];
    let mut infos = Vec::with_capacity(cuts.len() + 2);
    let storage = infos.as_ptr();
    let single = work.is_empty();
""", take, """
        let _ = timeline;
        infos.push(commands);
    }
""", finish, """
    assert_eq!(storage, infos.as_ptr());
    (infos, start..end)
}
""")
