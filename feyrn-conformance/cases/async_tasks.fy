// test {"ref": "§25", "out": "4\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        scoped n: AtomicInt = new AtomicInt <- 0;
        Tasks.scope <- ([scope] => {
            for i in 1..4 {
                scope.spawn <- ([] => {
                    n.add <- 1;
                });
            }
        });
        Console.log <- n.get;
    }
}
