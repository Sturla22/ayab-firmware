### Finite State Machine

The finite state machine is defined in the `Fsm` class.

| State  | Action |
     --: | :--
 `wait_for_machine` | Wait for a machine type.
 `Init`  | Wait for carriage to be put in the correct location.
 `Ready` | Wait to start operation.
 `Knit`  | Operate in knitting mode.
 `Test`  | Test the hardware.
 `Error` | Report a failed operation.

A tabular representation of state transitions follows.

| Transition      | Function / condition |
              --: | :--
 `wait_for_machine -> Init` | `Knitter::initMachine()`
 `wait_for_machine -> Test` | `Tester::startTest()`
 `Init  -> Test`  | `Tester::startTest()`  
 `Ready -> Test`  | `Tester::startTest()`  
 `Test  -> wait_for_machine`  | `Tester::quitCmd()`
 `Init  -> Ready` | `Knitter::isReady()`
 `Ready -> Knit`  | `Knitter::startKnitting()`
 `Knit  -> Init` | `m_workedOnLine && m_lastLineFlag`
