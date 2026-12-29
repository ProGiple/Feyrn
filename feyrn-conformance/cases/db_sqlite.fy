// test {"ref": "§38 SQLite", "out": "42\n", "modes": ["vm", "fbc"]}
import feyrn.db.*;
class Probe {
    main {
        try {
            scoped conn: Connection = Database.openSqlite <- ":memory:";
            scoped rows: ResultSet = conn.query <- "SELECT 40 + 2 AS answer";
            if rows.next {
                Console.log <- rows.getInt <- 0;
            } rows.close;
            conn.close;
        } else {
            Console.log <- "database error";
        }
    }
}
