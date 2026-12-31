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
            scope.spawn(move || {
                for step in 0..32u32 {
                    let id = thread_id * 1000 + step;
                    let input = format!("[{{\"id\":{id}}},{{\"id\":{}}}]", id + 1);
                    let out = program_ref.eval(input.as_bytes(), &opts).unwrap();
                    assert_eq!(out.exit_code, 0);
                    assert!(out.stderr.is_empty());
                    assert_eq!(out.stdout_lossy(), format!("[{id},{}]\n", id + 1));
                }
            });
        }
    });
}
