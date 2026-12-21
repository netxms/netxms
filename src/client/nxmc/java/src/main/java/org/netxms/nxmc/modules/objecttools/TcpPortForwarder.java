/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.nxmc.modules.objecttools;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.HashMap;
import java.util.Map;
import java.util.UUID;
import org.eclipse.swt.SWT;
import org.eclipse.swt.widgets.Display;
import org.eclipse.swt.widgets.Listener;
import org.netxms.client.NXCSession;
import org.netxms.client.TcpProxy;
import org.netxms.client.TextOutputListener;
import org.netxms.nxmc.base.widgets.MessageArea;
import org.netxms.nxmc.base.widgets.MessageAreaHolder;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * TCP port forwarder
 */
public class TcpPortForwarder
{
   private static final Logger logger = LoggerFactory.getLogger(TcpPortForwarder.class);

   /**
    * Loopback address used by forwarder clients (they connect to 127.0.0.1 explicitly)
    */
   private static final InetAddress LOOPBACK_ADDRESS = getIPv4LoopbackAddress();

   private UUID id;
   private Display display = null;
   private MessageAreaHolder messageArea = null;
   private NXCSession session;
   private long nodeId;
   private int remotePort;
   private InetAddress remoteAddress;
   private boolean useLocalAgent;
   private InetAddress clientAddress;
   private ServerSocket listener;
   private Listener displayDisposeListener = null;
   private int sessionId = 0;
   private int messageId = 0;
   private Map<Integer, Session> sessions = new HashMap<>();
   private TextOutputListener outputListener = null;
   private volatile boolean closed = false;

   /**
    * Create new port forwarder instance.
    *
    * @param session client session
    * @param nodeId target node ID
    * @param remotePort port number on target node
    * @param listenerTimeout listener timeout (0 for infinite)
    * @throws IOException if cannot setup local TCP port listener
    */
   public TcpPortForwarder(NXCSession session, long nodeId, int remotePort, int listenerTimeout) throws IOException
   {
      this(session, nodeId, false, Inet4Address.getLoopbackAddress(), remotePort, listenerTimeout);
   }

   /**
    * Create new port forwarder instance.
    *
    * @param session client session
    * @param nodeId target node ID
    * @param useLocalAgent if true, use agent directly on destination node and connect to loopback IP
    * @param remotePort port number on target node
    * @param listenerTimeout listener timeout (0 for infinite)
    * @throws IOException if cannot setup local TCP port listener
    */
   public TcpPortForwarder(NXCSession session, long nodeId, boolean useLocalAgent, int remotePort, int listenerTimeout) throws IOException
   {
      this(session, nodeId, useLocalAgent, Inet4Address.getLoopbackAddress(), remotePort, listenerTimeout);
   }

   /**
    * Create new port forwarder instance listening on loopback address.
    *
    * @param session client session
    * @param nodeId target node ID
    * @param useLocalAgent if true, use agent directly on destination node
    * @param remoteAddress IP address to connect to from target node (ignored if useLocalAgent is false)
    * @param remotePort port number on target node
    * @param listenerTimeout listener timeout (0 for infinite)
    * @throws IOException if cannot setup local TCP port listener
    */
   public TcpPortForwarder(NXCSession session, long nodeId, boolean useLocalAgent, InetAddress remoteAddress, int remotePort, int listenerTimeout) throws IOException
   {
      this(session, nodeId, useLocalAgent, remoteAddress, remotePort, listenerTimeout, LOOPBACK_ADDRESS);
   }

   /**
    * Create new port forwarder instance for given client. If client address is a loopback address, forwarder listens on loopback
    * address and accepts any local connection. Otherwise it listens on all interfaces and accepts connections only from given
    * client address.
    *
    * @param session client session
    * @param nodeId target node ID
    * @param useLocalAgent if true, use agent directly on destination node
    * @param remoteAddress IP address to connect to from target node (ignored if useLocalAgent is false)
    * @param remotePort port number on target node
    * @param listenerTimeout listener timeout (0 for infinite)
    * @param clientAddress address of the only client allowed to connect
    * @throws IOException if cannot setup local TCP port listener
    */
   public TcpPortForwarder(NXCSession session, long nodeId, boolean useLocalAgent, InetAddress remoteAddress, int remotePort, int listenerTimeout,
         InetAddress clientAddress) throws IOException
   {
      this.id = UUID.randomUUID();
      this.session = session;
      this.nodeId = nodeId;
      this.remoteAddress = remoteAddress;
      this.remotePort = remotePort;
      this.useLocalAgent = useLocalAgent;
      if (clientAddress.isLoopbackAddress())
      {
         this.clientAddress = null;
         listener = new ServerSocket(0, 0, LOOPBACK_ADDRESS);
      }
      else
      {
         this.clientAddress = clientAddress;
         listener = new ServerSocket();
         listener.bind(new InetSocketAddress(0));
      }
      listener.setSoTimeout(listenerTimeout);
   }

   /**
    * Run port forwarder (will start background thread accepting connection on local port).
    *
    * @throws Exception on any error
    */
   public void run() throws Exception
   {
      final Object mutex = new Object();
      Thread thread = new Thread(new Runnable() {
         @Override
         public void run()
         {
            logger.info("TCP port forwarder listening on port " + listener.getLocalPort() + " use local agent: " + useLocalAgent + " remote address " + remoteAddress.getHostAddress() +
                  " remote port " + remotePort);
            synchronized(mutex)
            {
               mutex.notifyAll();
            }
            try
            {
               while(true)
               {
                  final Socket socket = listener.accept();
                  if ((clientAddress != null) && !clientAddress.equals(socket.getInetAddress()))
                  {
                     logger.warn("TCP port forwarder on port " + listener.getLocalPort() + " rejected connection from " + socket.getInetAddress().getHostAddress() +
                           " (only " + clientAddress.getHostAddress() + " is allowed)");
                     socket.close();
                     continue;
                  }
                  try
                  {
                     final TcpProxy proxy = useLocalAgent ? session.setupTcpProxy(nodeId, remoteAddress, remotePort) : session.setupTcpProxy(nodeId, remotePort);
                     boolean started = false;
                     synchronized(sessions)
                     {
                        // Proxy setup may complete after close(), which would not see this session
                        if (!closed)
                        {
                           Session session = new Session(++sessionId, socket, proxy);
                           sessions.put(session.getId(), session);
                           session.start();
                           started = true;
                        }
                     }
                     if (!started)
                     {
                        logger.debug("TCP proxy setup for node " + nodeId + " remote port " + remotePort + " completed after port forwarder was closed");
                        proxy.close();
                        socket.close();
                     }
                     else if (messageId != 0)
                     {
                        display.asyncExec(() -> {
                           messageArea.deleteMessage(messageId);
                           messageId = 0;
                        });
                     }
                  }
                  catch(Exception e)
                  {
                     String nodeName = session.getObjectName(nodeId);
                     if (closed)
                     {
                        // Message area or output may already belong to a newer session
                        logger.debug("TCP port forwarder for node " + nodeName + " remote port " + remotePort + " session setup error after port forwarder was closed", e);
                     }
                     else
                     {
                        logger.error("TCP port forwarder for node " + nodeName + " remote port " + remotePort + " session setup error", e);

                        String emsg = e.getLocalizedMessage();
                        String msg = String.format("TCP port forwarder for node %s remote port %d session setup error (%s)",
                              nodeName, remotePort, (emsg != null) && !emsg.isEmpty() ? emsg : e.getClass().getCanonicalName());

                        if (outputListener != null)
                        {
                           outputListener.messageReceived("\n*** " + msg + " ***\n");
                        }
                        else if ((display != null) && (messageArea != null))
                        {
                           display.asyncExec(() -> {
                              if (messageId != 0)
                                 messageArea.deleteMessage(messageId);
                              messageId = messageArea.addMessage(MessageArea.ERROR, msg);
                           });
                        }
                     }

                     socket.close();
                  }
               }
            }
            catch(Exception e)
            {
               if (closed)
                  logger.debug("TCP port forwarder listener loop stopped (port forwarder closed)");
               else
                  logger.error("TCP port forwarder listener loop error", e);
            }
            finally
            {
               try
               {
                  listener.close();
               }
               catch(IOException e)
               {
               }
               removeDisplayDisposeListener();
            }
         }
      }, "TcpForwarder");
      thread.setDaemon(true);
      synchronized(mutex)
      {
         thread.start();
         mutex.wait(); // wait for listener thread start
         Thread.sleep(100); // Additional wait to ensure that accept() is called on listening socket
      }
   }

   /**
    * Close port forwarder. Will also close all underlying TCP proxy objects.
    */
   public void close()
   {
      logger.debug("Closing TCP forwarder instance on port " + listener.getLocalPort());
      closed = true;
      try
      {
         listener.close();
      }
      catch(Exception e)
      {
         logger.debug("Error closing listening socket", e);
      }

      synchronized(sessions)
      {
         for(Session s : sessions.values())
            s.close();
         sessions.clear();
      }
   }

   /**
    * Close this port forwarder when its display is disposed (on desktop when application exits, on web when user session ends).
    * Display must be set before calling this method. Must be called from UI thread.
    */
   public void closeOnDisplayDispose()
   {
      final Listener l = (e) -> close();
      synchronized(this)
      {
         if (closed || listener.isClosed())
            return;
         displayDisposeListener = l;
      }
      display.addListener(SWT.Dispose, l);
   }

   /**
    * Remove display dispose listener (if set) after listener loop stops
    */
   private void removeDisplayDisposeListener()
   {
      final Listener l;
      synchronized(this)
      {
         l = displayDisposeListener;
         displayDisposeListener = null;
      }
      if (l == null)
         return;
      try
      {
         display.asyncExec(() -> {
            if (!display.isDisposed())
               display.removeListener(SWT.Dispose, l);
         });
      }
      catch(Exception e)
      {
         // Display already disposed
      }
   }

   /**
    * Get IPv4 loopback address (127.0.0.1).
    *
    * @return IPv4 loopback address
    */
   private static InetAddress getIPv4LoopbackAddress()
   {
      try
      {
         return InetAddress.getByAddress(new byte[] { 127, 0, 0, 1 });
      }
      catch(Exception e)
      {
         return InetAddress.getLoopbackAddress();
      }
   }

   /**
    * Get local port number.
    *
    * @return local port number
    */
   public int getLocalPort()
   {
      return listener.getLocalPort();
   }

   /**
    * @return the consoleOutputStream
    */
   public TextOutputListener getConsoleOutputStream()
   {
      return outputListener;
   }

   /**
    * @param consoleOutputStream the consoleOutputStream to set
    */
   public void setConsoleOutputListener(TextOutputListener consoleOutputStream)
   {
      this.outputListener = consoleOutputStream;
   }

   /**
    * @return the display
    */
   public Display getDisplay()
   {
      return display;
   }

   /**
    * @param display the display to set
    */
   public void setDisplay(Display display)
   {
      this.display = display;
   }

   /**
    * @return the messageArea
    */
   public MessageAreaHolder getMessageArea()
   {
      return messageArea;
   }

   /**
    * @param messageArea the messageArea to set
    */
   public void setMessageArea(MessageAreaHolder messageArea)
   {
      this.messageArea = messageArea;
   }

   /**
    * Get unique ID of this forwarder.
    *
    * @return unique ID of this forwarder
    */
   public UUID getId()
   {
      return id;
   }

   /**
    * Port forwarding session
    */
   private class Session
   {
      private int id;
      private Socket socket;
      private TcpProxy proxy;
      private Thread socketReaderThread;
      private Thread proxyReaderThread;

      /**
       * Create new session.
       *
       * @param id session ID
       * @param socket local socket
       * @param proxy TCP proxy session
       */
      public Session(int id, Socket socket, TcpProxy proxy)
      {
         this.id = id;
         this.socket = socket;
         this.proxy = proxy;

         socketReaderThread = new Thread(new Runnable() {
            @Override
            public void run()
            {
               logger.info("Socket reader started");
               socketReader();
            }
         }, "Session-" + id + "-Socket");
         socketReaderThread.setDaemon(true);

         proxyReaderThread = new Thread(new Runnable() {
            @Override
            public void run()
            {
               logger.info("Proxy reader started");
               proxyReader();
            }
         }, "Session-" + id + "-Proxy");
         proxyReaderThread.setDaemon(true);
      }

      /**
       * Start session threads. Proxy reader goes first because socket reader joins it on exit.
       */
      public void start()
      {
         proxyReaderThread.start();
         socketReaderThread.start();
      }

      /**
       * Close session
       */
      public void close()
      {
         Socket socket = this.socket;
         if (socket == null)
            return; // Already closed by reader threads

         try
         {
            socket.shutdownInput();
         }
         catch(IOException e)
         {
         }

         try
         {
            socket.shutdownOutput();
         }
         catch(IOException e)
         {
         }
      }

      /**
       * @return the id
       */
      public int getId()
      {
         return id;
      }

      /**
       * Local socket reader thread
       */
      private void socketReader()
      {
         try
         {
            InputStream in = socket.getInputStream();
            byte[] buffer = new byte[32768];
            while(true)
            {
               int bytes = in.read(buffer);
               if (bytes <= 0)
               {
                  logger.info("Exit code " + bytes + " while reading socket input stream");
                  break;
               }
               proxy.getOutputStream().write(buffer, 0, bytes);
            }
         }
         catch(Exception e)
         {
            logger.error("Socket reader exception", e);
         }

         proxy.close();

         logger.info("Waiting for proxy reader to stop");
         try
         {
            proxyReaderThread.join();
         }
         catch(InterruptedException e)
         {
            logger.error("Thread join exception", e);
         }

         try
         {
            socket.close();
         }
         catch(IOException e)
         {
         }
         logger.info("Socket reader terminated");

         synchronized(sessions)
         {
            sessions.remove(id);
         }

         socket = null;
         proxy = null;
      }

      /**
       * Proxy reader thread
       */
      private void proxyReader()
      {
         try
         {
            InputStream in = proxy.getInputStream();
            OutputStream out = socket.getOutputStream();
            byte[] buffer = new byte[32768];
            while(true)
            {
               int bytes = in.read(buffer);
               if (bytes <= 0)
               {
                  logger.info("Exit code " + bytes + " while reading proxy input stream");
                  break;
               }
               out.write(buffer, 0, bytes);
            }
         }
         catch(Exception e)
         {
            logger.error("Proxy reader exception", e);
         }

         logger.info("Proxy reader requesting local socket closure");
         try
         {
            socket.close();
         }
         catch(IOException e)
         {
         }
         logger.info("Proxy reader terminated");
      }
   }
}
