import feyrn.core.Console;
import feyrn.core.Reflect;

class Service {
    public greet (string) {
        -arg name: string;
        return "Hello, $[name]!";
    }
}

class LoggingPrototype {
    extend this public Prototype<Service>;

    public override onCallMethod (any?) {
        -arg call: MethodCall;
        Console.log <- "calling method";
        return call.invoke;
    }

    public class-manage wrap (Service) {
        -arg svc: Service;
        return Prototype.of <- svc, classOf(LoggingPrototype);
    }
}
