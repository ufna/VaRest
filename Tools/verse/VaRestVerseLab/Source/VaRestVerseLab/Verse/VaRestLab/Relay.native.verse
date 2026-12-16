# VaRest Verse Lab. Only a fixed loopback service is visible to this experiment.
Echo<native><public>(Value:int)<computes>:int
OpenSession<native><public>():logic
CloseSession<native><public>():void
BeginProfile<native><public>():int
BeginRetryProbe<native><public>():int
BeginCancelProbe<native><public>():int
# 0 unknown, 1 pending, 2 ready, 3 failed, 4 canceled.
PollState<native><public>(Ticket:int):int
Cancel<native><public>(Ticket:int):logic
Release<native><public>(Ticket:int):void
HttpStatus<native><public>(Ticket:int):int
Attempts<native><public>(Ticket:int):int
ErrorKind<native><public>(Ticket:int):int
CanRetry<native><public>(Ticket:int):logic
DisplayName<native><public>(Ticket:int):string
PlayerLevel<native><public>(Ticket:int):int
PlayerOnline<native><public>(Ticket:int):logic
