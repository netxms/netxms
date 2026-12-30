/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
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
package org.netxms.tcpproxy;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertTrue;
import java.nio.file.Files;
import java.nio.file.Path;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import ch.qos.logback.classic.Level;
import ch.qos.logback.classic.Logger;
import ch.qos.logback.classic.LoggerContext;
import ch.qos.logback.classic.joran.JoranConfigurator;
import ch.qos.logback.classic.util.LogbackMDCAdapter;
import ch.qos.logback.core.ConsoleAppender;

/**
 * Tests for bundled logback configuration
 */
public class LogbackConfigurationTest
{
   private final LoggerContext context = new LoggerContext();

   @TempDir
   Path tempDir;

   @AfterEach
   void stopContext()
   {
      context.stop();
   }

   /**
    * Load bundled configuration into test logger context.
    *
    * @return root logger
    */
   private Logger configure() throws Exception
   {
      context.setMDCAdapter(new LogbackMDCAdapter());
      JoranConfigurator configurator = new JoranConfigurator();
      configurator.setContext(context);
      configurator.doConfigure(getClass().getResource("/logback.xml"));
      return context.getLogger(Logger.ROOT_LOGGER_NAME);
   }

   @Test
   void testConsoleLogging() throws Exception
   {
      Logger root = configure();
      assertTrue(root.getAppender("CONSOLE") instanceof ConsoleAppender);
      assertNull(root.getAppender("LOGFILE"));
      assertEquals(Level.INFO, root.getLevel());
   }

   @Test
   void testConsoleDebugLogging() throws Exception
   {
      context.putProperty("nxtcpproxy.debug", "true");
      Logger root = configure();
      assertTrue(root.getAppender("CONSOLE") instanceof ConsoleAppender);
      assertEquals(Level.DEBUG, root.getLevel());
   }

   @Test
   void testFileLogging() throws Exception
   {
      Path logFile = tempDir.resolve("nxtcpproxy.log");
      context.putProperty("nxtcpproxy.logfile", logFile.toString());

      Logger root = configure();
      assertNotNull(root.getAppender("LOGFILE"));
      assertNull(root.getAppender("CONSOLE"));

      context.getLogger("test").debug("test message");
      assertTrue(Files.readString(logFile).contains("test message"));
   }
}
