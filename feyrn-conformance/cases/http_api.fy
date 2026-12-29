// test {"ref": "§33", "modes": ["check"]}
import feyrn.net.http.HttpContext;
class Probe {
    respond {
        -arg ctx: HttpContext;
        ctx.status <- 200;
        ctx.text <- "ok";
    }
    main {
        Console.log <- 1;
    }
}
