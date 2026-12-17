/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2025 Raden Solutions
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
package org.netxms.nxmc;

import static org.eclipse.rap.rwt.RWT.getClient;
import java.io.File;
import java.lang.reflect.InvocationTargetException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collection;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;
import org.apache.commons.codec.binary.Base64;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.MessageDialog;
import org.eclipse.jface.dialogs.ProgressMonitorDialog;
import org.eclipse.jface.operation.IRunnableWithProgress;
import org.eclipse.jface.resource.JFaceResources;
import org.eclipse.jface.window.ApplicationWindow;
import org.eclipse.jface.window.Window;
import org.eclipse.jface.window.Window.IExceptionHandler;
import org.eclipse.rap.json.JsonObject;
import org.eclipse.rap.rwt.RWT;
import org.eclipse.rap.rwt.application.EntryPoint;
import org.eclipse.rap.rwt.client.service.ExitConfirmation;
import org.eclipse.rap.rwt.client.service.JavaScriptExecutor;
import org.eclipse.rap.rwt.client.service.StartupParameters;
import org.eclipse.rap.rwt.internal.application.ApplicationContextImpl;
import org.eclipse.rap.rwt.internal.service.ContextProvider;
import org.eclipse.rap.rwt.remote.AbstractOperationHandler;
import org.eclipse.rap.rwt.remote.RemoteObject;
import org.eclipse.rap.rwt.service.ServerPushSession;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Display;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.base.VersionInfo;
import org.netxms.certificate.manager.CertificateManagerProvider;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.ProtocolVersionException;
import org.netxms.client.SessionNotification;
import org.netxms.client.constants.AuthenticationType;
import org.netxms.client.constants.RCC;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Dashboard;
import org.netxms.client.objects.NetworkMap;
import org.netxms.nxmc.base.UIElementFilter;
import org.netxms.nxmc.base.dialogs.PasswordExpiredDialog;
import org.netxms.nxmc.base.dialogs.ProtocolVersionMismatchDialog;
import org.netxms.nxmc.base.login.LoginCredentials;
import org.netxms.nxmc.base.login.LoginDialog;
import org.netxms.nxmc.base.login.LoginJob;
import org.netxms.nxmc.base.login.LoginProgressDialog;
import org.netxms.nxmc.base.windows.MainWindow;
import org.netxms.nxmc.base.windows.PopOutViewWindow;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.dashboards.views.AdHocDashboardView;
import org.netxms.nxmc.modules.datacollection.MappingTableCache;
import org.netxms.nxmc.modules.datacollection.widgets.helpers.DataCollectionDisplayInfo;
import org.netxms.nxmc.modules.logviewer.LogDescriptorRegistry;
import org.netxms.nxmc.modules.networkmaps.views.AdHocPredefinedMapView;
import org.netxms.nxmc.modules.objects.MaintenanceTimePeriods;
import org.netxms.nxmc.modules.objects.ObjectIcons;
import org.netxms.nxmc.modules.objecttools.ObjectToolsCache;
import org.netxms.nxmc.modules.snmp.shared.MibCache;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.xnap.commons.i18n.I18n;
import jakarta.servlet.http.Cookie;

/**
 * Application startup code
 */
public class Startup implements EntryPoint, StartupParameters
{
   private static final String LOGIN_COOKIE_NAME = "nxmcSessionLogin";

   // Login cookie update interval in milliseconds. Authentication token of client session is replaced every 3 minutes and expires
   // in 10 minutes (5 minutes for the one issued at login).
   private static final int LOGIN_COOKIE_UPDATE_INTERVAL = 60000;

   private static final String ACTIVITY_TIMESTAMP_PROPERTY = "ActivityTimestamp";

   private static final Logger logger = LoggerFactory.getLogger(Startup.class);

   private I18n i18n = LocalizationHelper.getI18n(Startup.class);
   private Display display;

   static
   {
      Window.setExceptionHandler(new IExceptionHandler() {
         @Override
         public void handleException(Throwable t)
         {
            if (t instanceof ThreadDeath)
            {
               // Don't catch ThreadDeath as this is a normal occurrence when UI thread is terminated
               throw (Error)t;
            }
            logger.error("Unhandled event loop exception", t);
         }
      });
   }

   /**
    * @see org.eclipse.rap.rwt.application.EntryPoint#createUI()
    */
   @Override
   public int createUI()
   {
      Thread.currentThread().setPriority(Math.min(Thread.MAX_PRIORITY, Thread.NORM_PRIORITY + 1));

      File tempDir = (File)RWT.getUISession().getHttpSession().getServletContext().getAttribute("javax.servlet.context.tempdir");
      if (tempDir == null)
      {
         tempDir = (File)RWT.getUISession().getHttpSession().getServletContext().getAttribute("jakarta.servlet.context.tempdir");
      }
      File stateDir = new File(tempDir + File.separator + "state");
      if (!stateDir.isDirectory())
      {
         stateDir.mkdir();
      }

      logger.info("NetXMS Management Console version " + VersionInfo.version() + " starting");
      logger.info("State directory: " + stateDir.getAbsolutePath());

      StringBuilder sb = new StringBuilder();
      for(String themeId : ((ApplicationContextImpl)RWT.getApplicationContext()).getThemeManager().getRegisteredThemeIds())
      {
         if (sb.length() > 0)
            sb.append(", ");
         sb.append(themeId);
      }
      logger.info("Registered themes: " + sb.toString());

      PreferenceStore.open(stateDir.getAbsolutePath());
      String language = getParameter("lang");
      if ((language == null) || language.isEmpty())
         language = PreferenceStore.getInstance().getAsString("nxmc.language", "en");
      logger.info("Language: " + language);
      RWT.setLocale(LocalizationHelper.localeFromLanguageCode(language));

      // Important: create display only after locale is in place
      display = new Display();

      display.setData(RWT.CANCEL_KEYS, new String[] { "CTRL+E", "CTRL+F", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10" });
      display.setData(RWT.ACTIVE_KEYS, new String[] { "CTRL+E", "CTRL+F", "CTRL+F2", "F5", "F7", "F8", "F10" });

      // Important: set state dir on Registry only after locale is in place: Registry construction
      // instantiates all perspectives, whose names are translated at construction time.
      Registry.setStateDir(stateDir);

      DateFormatFactory.createInstance();
      SharedIcons.init();
      StatusDisplayInfo.init(display);
      ObjectIcons.init(display);
      DataCollectionDisplayInfo.init();

      boolean kioskMode = false;
      Window window = null;
      String popoutId = getParameter("pop-out-id");
      if (popoutId != null)
      {
         window = PopOutViewWindow.create(popoutId);
         if (window == null)
         {
            logger.info("Application instance exit (invalid pop-out request ID)");
            display.dispose();
            return 0;
         }

         display.addListener(SWT.Dispose, (e) -> {
            logger.info("Pop-out display disposed");
            Registry.dispose();
         });
      }
      else
      {
         if (!doLogin())
         {
            logger.info("Application instance exit (cannot login)");
            display.dispose();
            return 0;
         }

         DateFormatFactory.updateTimeZone();

         display.addListener(SWT.Dispose, (e) -> {
            logger.info("Main display disposed");
            PopOutViewWindow.closeAll(display);
            NXCSession session = Registry.getSession(display);
            if (session != null)
               session.disconnect();
            Registry.dispose();
         });

         kioskMode = Boolean.parseBoolean(getParameter("kiosk-mode"));
         if (!kioskMode)
         {
            MainWindow w = new MainWindow();
            Registry.setMainWindow(w);
            window = w;
         }

         String dashboardId = getParameter("dashboard");
         logger.debug("Dashboard=" + dashboardId);
         if (dashboardId != null)
         {
            Dashboard dashboard = getObjectById(dashboardId, Dashboard.class);
            if (dashboard != null)
            {
               final AdHocDashboardView view = new AdHocDashboardView(0, dashboard, null);
               if (kioskMode)
               {
                  window = PopOutViewWindow.create(view);
               }
               else
               {
                  ((MainWindow)window).addPostOpenRunnable(() -> Display.getCurrent().asyncExec(() -> PopOutViewWindow.open(view)));
               }
            }
            else
            {
               logger.warn("Cannot find dashboard object with name or ID \"" + dashboardId + "\"");
            }
         }

         String mapId = getParameter("map");
         logger.debug("Map=" + mapId);
         if (mapId != null)
         {
            NetworkMap map = getObjectById(mapId, NetworkMap.class);
            if (map != null)
            {
               final AdHocPredefinedMapView view = new AdHocPredefinedMapView(map.getObjectId(), map);
               if (kioskMode)
               {
                  window = PopOutViewWindow.create(view);
               }
               else
               {
                  ((MainWindow)window).addPostOpenRunnable(() -> Display.getCurrent().asyncExec(() -> PopOutViewWindow.open(view)));
               }
            }
            else
            {
               logger.warn("Cannot find map object with name or ID \"" + mapId + "\"");
            }
         }

         if (window == null)
         {
            window = new ApplicationWindow(null) {
               @Override
               protected int getShellStyle()
               {
                  return SWT.NO_TRIM;
               }

               @Override
               protected void configureShell(Shell shell)
               {
                  super.configureShell(shell);
                  shell.setMaximized(true);
               }

               @Override
               protected Control createContents(Composite parent)
               {
                  Composite content = new Composite(parent, SWT.NONE);
                  content.setLayout(new GridLayout());
                  Label label = new Label(content, SWT.NONE);
                  label.setText(i18n.tr("Invalid resource ID"));
                  label.setFont(JFaceResources.getBannerFont());
                  return content;
               }
            };
         }

         window.setBlockOnOpen(true);
      }

      NXCSession session = Registry.getSession();
      PreferenceStore.getInstance().attachSession(session);
      DateFormatFactory.updateFromPreferences();
      DateFormatFactory.updateTimeZone();
      String serverLanguage = PreferenceStore.getInstance().getAsString("nxmc.language", "en");
      if (!serverLanguage.equals(language))
      {
         MessageDialogHelper.openInformation(null, i18n.tr("Language"),
               i18n.tr("Language selected in your user preferences ({0}) differs from the current one. You have to reload the page for the change to take effect.", serverLanguage));
      }
      MaintenanceTimePeriods.init(session);
      if (popoutId == null)
      {
         // Client session level data is shared with pop-out windows through registry and should be initialized only once.
         // Disconnect is also handled only by the window that owns client session - it closes pop-out windows on exit.
         MibCache.init(session, display);
         LogDescriptorRegistry.attachSession(display, session);
         MappingTableCache.attachSession(display, session);
         Registry.setSingleton(UIElementFilter.class, new UIElementFilter(session));
         session.addListener((n) -> processSessionNotification(n));
      }
      else
      {
         // Tool icons are tied to the pop-out display.
         ObjectToolsCache.attachSession(display, session);
      }

      if (!kioskMode)
      {
         ExitConfirmation exitConfirmation = RWT.getClient().getService(ExitConfirmation.class);
         exitConfirmation.setMessage(i18n.tr("This will terminate your current session. Are you sure?"));
      }

      ServerPushSession pushSession = new ServerPushSession();
      pushSession.start();

      int inactivityTimeout = session.getClientConfigurationHintAsInt("InactivityTimeout", 0);
      if (inactivityTimeout > 0)
      {
         // Timestamp is kept in registry storage shared with pop-out windows, so input in any of them counts as activity
         if (popoutId == null)
            setInactivityHandler(inactivityTimeout);
         else
            startActivityTracker((AtomicLong)Registry.getProperty(ACTIVITY_TIMESTAMP_PROPERTY));
      }
      else
      {
         logger.debug("User inactivity timer not set");
      }

      logger.debug("About to open {} window", (window instanceof MainWindow) ? "main" : "pop-out");
      window.open();

      pushSession.stop();

      logger.info("Application instance exit");
      display.dispose();

      return 0;
   }

   /**
    * Set session inactivity handler. Must be called only by window that owns client session.
    *
    * @param inactivityTimeout inactivity timeout in seconds
    */
   private void setInactivityHandler(int inactivityTimeout)
   {
      final AtomicLong activityTimestamp = new AtomicLong(System.currentTimeMillis());
      Registry.setProperty(ACTIVITY_TIMESTAMP_PROPERTY, activityTimestamp);
      startActivityTracker(activityTimestamp);

      final long inactivityTimeoutMs = inactivityTimeout * 1000L;
      Thread thread = new Thread(() -> {
         logger.debug("User inactivity timer started");
         while(true)
         {
            try
            {
               Thread.sleep(10000);
            }
            catch(InterruptedException e)
            {
            }
            if (activityTimestamp.get() < System.currentTimeMillis() - inactivityTimeoutMs)
            {
               logger.debug("User inactivity timer fired");
               Registry.getSession(display).disconnectInactiveSession();
               break;
            }
         }
      }, "InactivityTimer");
      thread.setDaemon(true);
      thread.start();
   }

   /**
    * Start tracking user input in current window.
    *
    * @param activityTimestamp timestamp of last user activity to update
    */
   private static void startActivityTracker(final AtomicLong activityTimestamp)
   {
      if (activityTimestamp == null)
         return;

      // Widget events are not used as activity indicator: RWT sends mouse and key events to the server
      // only for widgets that listen for them, and fires Modify, FocusIn, Selection etc. on programmatic
      // changes as well. Real user input is reported by client side script (activitytracker.js).
      RemoteObject activityTracker = RWT.getUISession().getConnection().createRemoteObject("netxms.ActivityTracker");
      activityTracker.setHandler(new AbstractOperationHandler() {
         @Override
         public void handleNotify(String event, JsonObject properties)
         {
            activityTimestamp.set(System.currentTimeMillis());
         }
      });
      activityTracker.listen("activity", true);
   }

   /**
    * Get object by ID
    *
    * @param objectId numeric object ID or object name
    * @param objectClass object class
    */
   @SuppressWarnings("unchecked")
   private <T extends AbstractObject> T getObjectById(String objectId, Class<T> objectClass)
   {
      NXCSession session = Registry.getSession();
      try
      {
         long id = Long.parseLong(objectId);
         return session.findObjectById(id, objectClass);
      }
      catch(NumberFormatException e)
      {
         return (T)session.findObjectByName(objectId, (o) -> objectClass.isInstance(o));
      }
   }

   /**
    * Show login dialog and perform login
    */
   private boolean doLogin()
   {
      boolean success = false;

      AppPropertiesLoader appProperties = new AppPropertiesLoader();

      // Server always from app properties
      String server = appProperties.getProperty("server", "127.0.0.1");

      boolean autoLoginOnReload = appProperties.getPropertyAsBoolean("autoLoginOnReload", true);

      // Credentials for automatic login - from URL parameters or, if not provided there, from cookie
      LoginCredentials urlCredentials = null;
      LoginCredentials cookieCredentials = null;
      if (getParameter("auto") != null)
      {
         String token = getParameter("token");
         urlCredentials = (token != null) ? LoginCredentials.forToken(server, token) :
               new LoginCredentials(server, getParameter("login"), getParameter("password"));
      }
      else if (autoLoginOnReload)
      {
         cookieCredentials = getCredentialsFromCookie(server);
      }

      boolean ignoreProtocolVersion = appProperties.getPropertyAsBoolean("ignoreProtocolVersion", false);
      boolean enableCompression = appProperties.getPropertyAsBoolean("enableCompression", true);

      LoginDialog loginDialog = new LoginDialog(appProperties);
      LoginCredentials credentials = (urlCredentials != null) ? urlCredentials : cookieCredentials;
      boolean autoConnect = (credentials != null);

      while(!success)
      {
         if (autoConnect)
         {
            autoConnect = false; // only auto-connect once
         }
         else
         {
            if (loginDialog.open() != Window.OK)
            {
               logger.info("Login cancelled by user - exiting");
               return false;
            }
            credentials = loginDialog.getCredentials(server);
         }

         LoginJob job = new LoginJob(display, credentials, ignoreProtocolVersion, enableCompression);

         LoginProgressDialog monitorDialog = new LoginProgressDialog(appProperties);
         try
         {
            monitorDialog.run(true, false, job);
            success = true;
         }
         catch(InvocationTargetException e)
         {
            Throwable cause = e.getCause();
            if ((credentials == cookieCredentials) && (cause instanceof NXCException) && (((NXCException)cause).getErrorCode() == RCC.ACCESS_DENIED))
            {
               // Normal situation if page was closed or disconnected for longer than token validity time
               logger.info("Authentication token from cookie was rejected by server, user has to login again");
               continue;
            }
            logger.error("Login job failed", cause);
            if (!(cause instanceof NXCException) || (((NXCException)cause).getErrorCode() != RCC.OPERATION_CANCELLED))
            {
               if (cause instanceof ProtocolVersionException)
                  new ProtocolVersionMismatchDialog(null, (ProtocolVersionException)cause).open();
               else
                  loginDialog.setErrorMessage(cause.getLocalizedMessage());
            }
         }
         catch(Exception e)
         {
            logger.error("Unexpected exception while running login job", e);
            loginDialog.setErrorMessage(i18n.tr("Internal error: {0}", e.toString()));
         }
      }

      CertificateManagerProvider.dispose();

      // Suggest user to change password if it is expired
      final NXCSession session = Registry.getSession();
      if ((session.getAuthenticationMethod() == AuthenticationType.PASSWORD) && session.isPasswordExpired())
      {
         requestPasswordChange(credentials.getPassword(), session);
      }

      // Warn user if 2FA setup is required
      if (session.isTwoFASetupRequired())
      {
         MessageDialog.openWarning(null, i18n.tr("Two-Factor Authentication Required"),
               i18n.tr("Your account requires two-factor authentication to be configured. You have {0} grace login(s) remaining. Please configure a two-factor authentication method in your user profile.", session.getTwoFAGraceLogins()));
      }

      // Login with credentials from URL is repeated on page reload without cookie, and should not replace cookie of another tab
      if (autoLoginOnReload && (credentials != urlCredentials))
         startLoginCookieUpdate(session, credentials.getUserName());

      return true;
   }

   /**
    * Store current authentication token of client session in login cookie and keep cookie up to date while this UI session exists.
    *
    * @param session client session
    * @param userName name of logged in user
    */
   private void startLoginCookieUpdate(NXCSession session, String userName)
   {
      final String initialToken = session.getAuthenticationToken();
      if (initialToken != null)
         storeCredentialsInCookie(initialToken, userName);

      display.timerExec(LOGIN_COOKIE_UPDATE_INTERVAL, new Runnable() {
         private String storedToken = initialToken;

         @Override
         public void run()
         {
            String token = session.getAuthenticationToken();
            if ((token != null) && !token.equals(storedToken))
            {
               storedToken = token;

               // Cookie is shared by all browser tabs: do not restore it after logout and do not replace cookie of different user
               LoginCredentials current = getCredentialsFromCookie(null);
               if ((current != null) && current.getUserName().equals(userName))
                  storeCredentialsInCookie(token, userName);
            }
            display.timerExec(LOGIN_COOKIE_UPDATE_INTERVAL, this);
         }
      });
   }

   /**
    * Store credentials in login cookie.
    *
    * @param token authentication token
    * @param userName name of the user token was issued for
    */
   private static void storeCredentialsInCookie(String token, String userName)
   {
      setLoginCookie(Base64.encodeBase64String((token + "`" + userName).getBytes(StandardCharsets.UTF_8)), -1);
   }

   /**
    * Set login cookie.
    *
    * @param value cookie value
    * @param maxAge maximum age in seconds (negative value for session cookie, 0 to delete cookie)
    */
   private static void setLoginCookie(String value, int maxAge)
   {
      Cookie cookie = new Cookie(LOGIN_COOKIE_NAME, value);
      cookie.setSecure(ContextProvider.getRequest().isSecure());
      cookie.setMaxAge(maxAge);
      cookie.setHttpOnly(true);
      ContextProvider.getResponse().addCookie(cookie);
   }

   /**
    * Get credentials from login cookie
    *
    * @param server server address to use in credentials
    * @return credentials or null if there is no valid login cookie
    */
   private static LoginCredentials getCredentialsFromCookie(String server)
   {
      Cookie[] cookies = ContextProvider.getRequest().getCookies();
      if (cookies != null)
      {
         for(int i = 0; i < cookies.length; i++)
         {
            Cookie cookie = cookies[i];
            if (LOGIN_COOKIE_NAME.equals(cookie.getName()))
            {
               String[] parts = new String(Base64.decodeBase64(cookie.getValue()), StandardCharsets.UTF_8).split("`", 2);
               return (parts.length == 2) ? LoginCredentials.forUserToken(server, parts[0], parts[1]) : null;
            }
         }
      }
      return null;
   }

   /**
    * @param currentPassword
    * @param session
    */
   private void requestPasswordChange(final String currentPassword, final NXCSession session)
   {
      final PasswordExpiredDialog dlg = new PasswordExpiredDialog(null, session.getGraceLogins());

      while(true)
      {
         if (dlg.open() != Window.OK)
            return;

         IRunnableWithProgress job = new IRunnableWithProgress() {
            @Override
            public void run(IProgressMonitor monitor) throws InvocationTargetException, InterruptedException
            {
               try
               {
                  monitor.setTaskName(i18n.tr("Changing password..."));
                  session.setUserPassword(session.getUserId(), dlg.getPassword(), currentPassword);
                  monitor.setTaskName("");
               }
               catch(Exception e)
               {
                  throw new InvocationTargetException(e);
               }
               finally
               {
                  monitor.done();
               }
            }
         };

         try
         {
            ProgressMonitorDialog monitorDialog = new ProgressMonitorDialog(null);
            monitorDialog.run(true, false, job);
            MessageDialogHelper.openInformation(null, i18n.tr("Information"), i18n.tr("Password changed successfully"));
            return;
         }
         catch(InvocationTargetException e)
         {
            MessageDialogHelper.openError(null, i18n.tr("Error"),
                  String.format(i18n.tr("Cannot change password (%s)"), e.getCause().getLocalizedMessage()));
         }
         catch(InterruptedException e)
         {
            logger.error("Unexpected exception while doing password change", e);
            MessageDialog.openError(null, i18n.tr("Internal error"), e.toString());
         }
      }
   }

   /**
    * Process session notifications
    *
    * @param n session notification
    */
   private void processSessionNotification(SessionNotification n)
   {
      switch(n.getCode())
      {
         case SessionNotification.CONNECTION_BROKEN:
            processDisconnect(i18n.tr("communication error"));
            break;
         case SessionNotification.INACTIVITY_TIMEOUT:
            processDisconnect(i18n.tr("session terminated due to inactivity"));
            break;
         case SessionNotification.SERVER_SHUTDOWN:
            processDisconnect(i18n.tr("server shutdown"));
            break;
         case SessionNotification.SESSION_KILLED:
            processDisconnect(i18n.tr("session terminated by administrator"));
            break;
      }
   }

   /**
    * Process session disconnect
    *
    * @param reason reason of disconnect
    * @param display current display
    */
   private void processDisconnect(String reason)
   {
      display.asyncExec(() -> {
         Shell shell = Registry.getMainWindowShell();
         MessageDialogHelper.openWarning(shell, i18n.tr("Disconnected"), i18n.tr("Connection with the server was lost ({0}). Application will now exit.", reason));

         prepareDisconnect();

         shell.dispose();

         JavaScriptExecutor executor = RWT.getClient().getService(JavaScriptExecutor.class);
         executor.execute("window.location.reload();");
      });
   }

   /**
    * @see org.eclipse.rap.rwt.client.service.StartupParameters#getParameterNames()
    */
   @Override
   public Collection<String> getParameterNames()
   {
      StartupParameters service = getClient().getService(StartupParameters.class);
      return service == null ? new ArrayList<String>() : service.getParameterNames();
   }

   /**
    * @see org.eclipse.rap.rwt.client.service.StartupParameters#getParameter(java.lang.String)
    */
   @Override
   public String getParameter(String name)
   {
      StartupParameters service = getClient().getService(StartupParameters.class);
      return service == null ? null : service.getParameter(name);
   }

   /**
    * @see org.eclipse.rap.rwt.client.service.StartupParameters#getParameterValues(java.lang.String)
    */
   @Override
   public List<String> getParameterValues(String name)
   {
      StartupParameters service = getClient().getService(StartupParameters.class);
      return service == null ? null : service.getParameterValues(name);
   }

   /**
    * Prepare session disconnect (disable exit confirmation, clear cookies, etc.)
    */
   public static void prepareDisconnect()
   {
      logger.debug("Preparing session disconnect");

      ExitConfirmation exitConfirmation = RWT.getClient().getService(ExitConfirmation.class);
      exitConfirmation.setMessage(null);

      logger.debug("Clearing cookies");
      setLoginCookie("", 0);
   }
}
