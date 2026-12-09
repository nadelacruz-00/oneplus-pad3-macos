// SPDX-License-Identifier: MIT
// The generated file contains the changed expressions from the runtime patch.
include!(env!("SUBMIT_EXPRESSIONS"));

#[test]
fn work_and_finale() {
    for len in 0usize..=8 {
        let work: Vec<u64> = (0..len as u64).collect();
        for mask in 0..(1 << len.saturating_sub(1)) {
            let cuts: Vec<_> = (1..len).filter(|n| mask & (1 << (n - 1)) != 0).collect();
            let mut bounds = vec![0];
            bounds.extend(&cuts);
            bounds.push(len);
            let expected: Vec<_> = bounds.windows(2).map(|pair| &work[pair[0]..pair[1]]).collect();
            let finale = [79];
            for folded in [false, true] {
                for tail in [&finale[..], &[][..]] {
                    let mut want = expected.clone();
                    if work.is_empty() { want.clear(); }
                    if work.is_empty() || !folded { want.push(tail); }
                    assert_eq!(infos(&work, &cuts, tail, folded, 0..len).0, want);
                }
            }
        }
    }
}

#[test]
fn one_encoder_with_two_command_buffers_keeps_its_summary() {
    let recorded = [79];
    let work = [11, 12];
    let (pieces, batch) = infos(&work, &[1], &[], true, 0..1);
    assert_eq!(pieces, [&work[..1], &work[1..]]);
    assert_eq!(&recorded[batch], &[79]);
}

#[test]
fn links() {
    static EVENTS: std::sync::Mutex<Vec<(u32,u64,u64,u64)>> = std::sync::Mutex::new(Vec::new());
    extern "C" fn capture(kind: u32, id: u64, cmd: u64, batch: u64) {
        EVENTS.lock().unwrap().push((kind,id,cmd,batch));
    }
    let work = [55, 55];
    let lead_and_finale = [80];
    let commands = work.iter().chain(&lead_and_finale).copied();
    let mut visited = 0;
    diagnostic_links(7, commands.clone().inspect(|_| visited += 1), 2);
    assert_eq!(visited, 0);
    DIAGNOSTIC_HOOK.set(capture).unwrap();
    diagnostic_links(7, std::iter::empty(), 2);
    assert!(EVENTS.lock().unwrap().is_empty());
    diagnostic_links(7, commands.inspect(|_| visited += 1), 2);
    assert_eq!(visited, 3);
    assert_eq!(*EVENTS.lock().unwrap(), [(45,7,55,2), (45,7,55,2), (45,7,80,2)]);
}
