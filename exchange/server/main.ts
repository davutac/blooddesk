import { serve } from "./server.ts";

const { port, stunPort } = await serve(8787, 3478);
console.log(`The exchange listens on ${port}, and for STUN on ${stunPort}/udp.`);
