use libbj::{EvalOptions, Program};

#[test]
fn program_is_send_sync_and_safe_to_share() {
    fn assert_send_sync<T: Send + Sync>() {}
    assert_send_sync::<Program>();

    let program = Program::compile("map(.id)").unwrap();
    let opts = EvalOptions::default().compact();

    std::thread::scope(|scope| {
        for thread_id in 0..4u32 {
            let program_ref = &program;
