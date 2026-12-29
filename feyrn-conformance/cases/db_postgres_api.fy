// test {"ref": "§38", "modes": ["check"]}
import feyrn.db.*;
class Probe {
    openDb (Connection~) {
        -arg cfg: DbConfig;
        return Database.openPostgres <- cfg;
    }
    main {
        Console.log <- 1;
    }
}
