// test {"ref": "§38 SQLite", "out": "0\n", "modes": ["vm", "fbc"]}
import feyrn.db.*;
class Probe {
    main {
        try {
            scoped c: Connection = Database.openSqlite <- ":memory:";
            c.execute <- "CREATE TABLE points (n INTEGER)";
            scoped tx: Transaction = c.beginTransaction;
            c.execute <- "INSERT INTO points VALUES (3)";
            tx.rollback;
            scoped rs: ResultSet = c.query <- "SELECT COUNT(*) FROM points";
            if rs.next {
                Console.log <- rs.getInt <- 0;
            } rs.close;
            c.close;
        } else {
            Console.log <- "database error";
        }
    }
}
