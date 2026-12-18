// Local integration fixture. Intentionally separate from the plugin and the offline Relay demo.
import { createServer } from 'node:http';
import { setTimeout as wait } from 'node:timers/promises';
import { buildSchema, graphql, GraphQLError } from 'graphql';
import { createHandler } from 'graphql-sse/lib/use/http';
import { useServer } from 'graphql-ws/use/ws';
import { WebSocketServer } from 'ws';

const schema = buildSchema(`
    type Pilot { displayName: String!, level: Int!, online: Boolean!, inventory: Int }
    type Query { pilot(id: ID!): Pilot!, count: Int!, balance: Int! }
    type Mutation { award(points: Int!): Int! }
    type Subscription { score(from: Int!): Int! }
`);
const ledger = new Map();
const restarted = new Set();
let calls = 0, balance = 0, sockets = 0, subscriptions = 0, drops = 0;
const query = schema.getQueryType().getFields();
query.pilot.resolve = (_, { id }) => ({
  displayName: id, level: 27, online: true,
  inventory() { throw new GraphQLError('Inventory unavailable', { extensions: { code: 'UNAVAILABLE' } }); }
});
query.count.resolve = () => ++calls;
query.balance.resolve = () => balance;
schema.getMutationType().getFields().award.resolve = (_, { points }, { key }) => {
  if (key && ledger.has(key)) return ledger.get(key);
  balance += points;
  if (key) ledger.set(key, balance);
  return balance;
};
schema.getSubscriptionType().getFields().score.subscribe = async function* (_, { from }) {
  for (let i = 0; i < 3; ++i) {
    await wait(65);
    yield {score: from + i};
  }
};
const stream = createHandler({schema});
const allowed = req => !req.headers.origin || /^http:\/\/(127\.0\.0\.1|localhost)(:\d+)?$/.test(req.headers.origin);
export const server = createServer(async (req, res) => {
  if (!allowed(req)) return res.writeHead(403).end();
  if (req.headers.origin) res.setHeader('Access-Control-Allow-Origin', req.headers.origin);
  if (req.method === 'OPTIONS') return res.writeHead(204, {'Access-Control-Allow-Headers':'content-type,idempotency-key,authorization', 'Access-Control-Allow-Methods':'POST,GET'}).end();
  if (req.url === '/') return res.writeHead(200, {'Content-Type':'text/html'}).end('<title>VaRest GraphQL fixture</title>');
  if (req.url === '/stats') return res.end(JSON.stringify({sockets, subscriptions, drops, balance, calls}));
  if (req.url !== '/graphql' || req.method !== 'POST') return res.writeHead(404).end();
  try {
    if (req.headers.accept?.includes('text/event-stream')) return await stream(req, res);
    let text = '';
    req.setEncoding('utf8');
    for await (const chunk of req) {
      text += chunk;
      if (text.length > 65536) return res.writeHead(413).end();
    }
    const {query: source, variables: variableValues, operationName} = JSON.parse(text);
    const key = req.headers['idempotency-key'];
    const replay = key && ledger.has(key);
    const result = await graphql({schema, source, variableValues, operationName, contextValue:{key}});
    // Commit once then lose the first acknowledgement to force a real idempotent retry.
    if (key && operationName === 'LostAck' && !replay) return res.writeHead(503).end();
    if (operationName === 'NoKey') return res.writeHead(503).end();
    if (operationName === 'Empty') return res.writeHead(204).end();
    if (operationName === 'Slow') await wait(400);
    if (operationName === 'NoStore') res.setHeader('Cache-Control', 'no-store');
    res.writeHead(result.data ? 200 : 400, {'Content-Type': 'application/graphql-response+json; charset=utf-8'});
    res.end(JSON.stringify({...result, extensions: {fixture: true}}));
  } catch {
    if (!res.headersSent) res.writeHead(400);
    res.end();
  }
});
const wss = new WebSocketServer({server, path:'/graphql', maxPayload:65536, verifyClient:({req})=>allowed(req)});
useServer({
  schema,
  onConnect(ctx) {
    ++sockets;
    return ctx.connectionParams?.fixture === 'relay';
  },
  onSubscribe(ctx, id, operation) {
    ++subscriptions;
    if (operation.operationName === 'Reconnect' && !restarted.has(ctx.connectionParams.run)) {
      restarted.add(ctx.connectionParams.run);
      ++drops;
      ctx.extra.socket.close(1012, 'restart');
    }
  }
}, wss);
server.listen(Number(process.env.PORT ?? '18779'), '127.0.0.1', () => console.log('READY', server.address().port));
