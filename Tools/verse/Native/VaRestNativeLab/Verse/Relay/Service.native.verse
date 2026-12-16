# The test permits only three fixed operations on a local Relay service.
BeginProfile<public><native>()<transacts>:int
RetryProbe<public><native>()<transacts>:int
SlowProbe<public><native>()<transacts>:int
CancelRequest<public><native>(Ticket:int)<transacts>:logic

StateCode<public><native>(Ticket:int)<reads>:int
HttpStatus<public><native>(Ticket:int)<reads>:int
AttemptCount<public><native>(Ticket:int)<reads>:int
ProfileLevel<public><native>(Ticket:int)<reads>:int
ProfileName<public><native>(Ticket:int)<reads>:string
ProfileOnline<public><native>(Ticket:int)<reads>:logic
