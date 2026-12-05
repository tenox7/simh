/* sim_mcp.h: the MCP server, what the rest of SIMH calls

   Every simulator built with USE_SIM_MCP serves MCP (the Model Context
   Protocol) on a private Unix socket, /tmp/simh-<uid>/<pid>.sock, and
   describes itself next to it in <pid>.json.  BIN/simh-mcp is the MCP
   server an agent starts: it finds the running simulators there and passes
   each tool call to one.  See mcp/README.md.

   Only plain C types here, so that the MCP sources (mcp/) need no SIMH
   headers.
*/

#ifndef SIM_MCP_H_
#define SIM_MCP_H_     0

#ifdef  __cplusplus
extern "C" {
#endif

#if defined(USE_SIM_MCP)

/* scp.c */
int sim_mcp_init (const char *sim_name);                /* start the server (0: it is off) */
void sim_mcp_done (void);                               /* remove the socket and registry file */
void sim_mcp_run (int running);                         /* the simulation starts (1) or stops (0) */
int sim_mcp_tick (void);                                /* 60 Hz, in the simulator's thread: nonzero asks */
                                                        /* sim_instr to return (SCPE_REMOTE) */
int sim_mcp_stopped (void);                             /* after sim_instr returned SCPE_REMOTE: */
#define SIM_MCP_NOT_OURS    0                           /*   MCP did not ask for the stop */
#define SIM_MCP_RESUME      1                           /*   its work is done: run on */
#define SIM_MCP_EXIT        2                           /*   leave the simulator */

/* sim_video.c */
void sim_mcp_draw (int vw, int vh, int x, int y, int w, int h, const unsigned int *buf);
void sim_mcp_pointer (int x, int y, int visible);       /* where the guest's pointer is */
int vid_mcp_key (unsigned int key, int down);           /* a SIM_KEY_xxx event (0: no keyboard) */
int vid_mcp_mouse (int dx, int dy, int b1, int b2, int b3); /* a mouse event (0: no room) */
int vid_mcp_active (void);                              /* a video window is open */

/* scp.c, for mcp/machine.c (the simulator is stopped) */
int sim_mcp_boot (const char *devname, char *msg, int msglen); /* BOOT <dev> without a new RUN */
int sim_mcp_is_run_cmd (const char *name);              /* RUN, GO, BOOT, CONT, STEP, NEXT */
extern int sim_mcp_in_scp;                              /* an MCP scp command runs: RUN and its kind refuse */
int sim_mcp_is_exit_cmd (const char *name);

#else

#define sim_mcp_init(n)                 0
#define sim_mcp_done()
#define sim_mcp_run(r)
#define sim_mcp_stopped()               0
#define sim_mcp_draw(vw,vh,x,y,w,h,b)
#define sim_mcp_pointer(x,y,v)

#endif

#ifdef  __cplusplus
}
#endif

#endif
