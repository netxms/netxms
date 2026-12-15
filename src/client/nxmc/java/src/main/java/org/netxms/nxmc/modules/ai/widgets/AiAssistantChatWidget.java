/**
 * NetXMS - open source network management system
 * Copyright (C) 2025-2026 Raden Solutions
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
package org.netxms.nxmc.modules.ai.widgets;

import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.function.LongConsumer;
import org.commonmark.Extension;
import org.commonmark.ext.autolink.AutolinkExtension;
import org.commonmark.ext.footnotes.FootnotesExtension;
import org.commonmark.ext.gfm.strikethrough.StrikethroughExtension;
import org.commonmark.ext.gfm.tables.TablesExtension;
import org.commonmark.ext.image.attributes.ImageAttributesExtension;
import org.commonmark.ext.ins.InsExtension;
import org.commonmark.ext.task.list.items.TaskListItemsExtension;
import org.commonmark.node.Node;
import org.commonmark.parser.Parser;
import org.commonmark.renderer.html.HtmlRenderer;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.resource.ImageDescriptor;
import org.eclipse.jface.util.IPropertyChangeListener;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.browser.Browser;
import org.eclipse.swt.browser.BrowserFunction;
import org.eclipse.swt.browser.ProgressEvent;
import org.eclipse.swt.browser.ProgressListener;
import org.eclipse.swt.custom.CLabel;
import org.eclipse.swt.events.KeyEvent;
import org.eclipse.swt.events.KeyListener;
import org.eclipse.swt.events.MouseAdapter;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.graphics.RGB;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.ProgressBar;
import org.eclipse.swt.widgets.Text;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.ai.AiChatHistory;
import org.netxms.client.ai.AiChatResponse;
import org.netxms.client.ai.AiContextUsage;
import org.netxms.client.ai.AiToolCall;
import org.netxms.client.ai.AiQuestion;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.constants.RCC;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.ai.AiChatContext;
import org.netxms.nxmc.modules.ai.dialogs.AiChatHistoryDialog;
import org.netxms.nxmc.modules.objects.widgets.helpers.BaseObjectLabelProvider;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ColorConverter;
import org.netxms.nxmc.tools.ImageCache;
import org.netxms.nxmc.tools.WidgetHelper;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.xnap.commons.i18n.I18n;

/**
 * AI assistant chat widget - contains the chat browser, input field, and message handling.
 */
public class AiAssistantChatWidget extends Composite implements SessionListener
{
   private static final Logger logger = LoggerFactory.getLogger(AiAssistantChatWidget.class);
   private static final List<Extension> extensions =
         List.of(AutolinkExtension.create(), FootnotesExtension.builder().inlineFootnotes(true).build(), ImageAttributesExtension.create(), InsExtension.create(),
               TaskListItemsExtension.create(), StrikethroughExtension.create(), TablesExtension.create());

   private final I18n i18n = LocalizationHelper.getI18n(AiAssistantChatWidget.class);

   private NXCSession session;
   private View view;
   private volatile long chatId;
   private LongConsumer chatChangeListener = null;
   private int displayGeneration = 0; // incremented when chat display is reset, so that responses to earlier requests are discarded
   private long boundIncidentId;
   private boolean withContext;
   private Object context = null;
   private String lastSentContext = null;
   private Browser chatBrowser;
   private CLabel contextName;
   private Text chatInput;
   private Label contextUsageLabel;
   private ProgressBar contextUsageGauge;
   private StringBuilder chatContent;
   private AiQuestion pendingQuestion;
   private String currentMessageId;
   private Image imageUnknownContext;
   private ImageCache imageCache;
   private BaseObjectLabelProvider objectLabelProvider;
   private List<ChatMessage> messages;

   /**
    * Represents a single chat message for export purposes.
    */
   private static class ChatMessage
   {
      final boolean isUser;
      final String content;
      final long timestamp;

      ChatMessage(boolean isUser, String content)
      {
         this(isUser, content, System.currentTimeMillis());
      }

      ChatMessage(boolean isUser, String content, long timestamp)
      {
         this.isUser = isUser;
         this.content = content;
         this.timestamp = timestamp;
      }
   }

   /**
    * Create AI assistant chat widget
    *
    * @param parent parent composite
    * @param style widget style
    * @param view owning view
    * @param boundIncidentId incident ID to bind the chat to (0 for general chat)
    */
   public AiAssistantChatWidget(Composite parent, int style, View view, long boundIncidentId, boolean withContext)
   {
      super(parent, style);
      this.view = view;
      this.boundIncidentId = boundIncidentId;
      this.withContext = withContext;
      this.session = Registry.getSession();
      this.chatContent = new StringBuilder();
      this.messages = new ArrayList<>();

      imageUnknownContext = ResourceManager.getImage("icons/ai/unknown-context.png");
      imageCache = new ImageCache();
      objectLabelProvider = new BaseObjectLabelProvider();

      createContent();

      final PreferenceStore ps = PreferenceStore.getInstance();
      final IPropertyChangeListener themeChangeListener = (event) -> {
         if (event.getProperty().equals("CurrentTheme"))
         {
            // Theme engine is reloaded after preference change, so read theme colors later
            getDisplay().asyncExec(() -> {
               if (!isDisposed())
                  updateBrowserContent();
            });
         }
      };
      ps.addPropertyChangeListener(themeChangeListener);

      session.addListener(this);
      addDisposeListener((e) -> {
         ps.removePropertyChangeListener(themeChangeListener);
         session.removeListener(AiAssistantChatWidget.this);
         imageUnknownContext.dispose();
         imageCache.dispose();
         objectLabelProvider.dispose();
      });
   }

   /**
    * Create chat page header (document head with styles from current theme and scripts, and opening of chat container)
    *
    * @return chat page header
    */
   private static String createPageHeader()
   {
      StringBuilder html = new StringBuilder();
      html.append("<!DOCTYPE html>");
      html.append("<html><head>");
      RGB chatViewBackground = ThemeEngine.getBackgroundColor("AiAssistant.ChatView").getRGB();
      RGB chatViewText = ColorConverter.selectTextColorByBackgroundColor(chatViewBackground);
      RGB userBackground = ThemeEngine.getBackgroundColor("AiAssistant.UserMessage").getRGB();
      RGB assistantBackground = ThemeEngine.getBackgroundColor("AiAssistant.AssistantMessage").getRGB();
      String assistantText = ColorConverter.rgbToCss(ColorConverter.selectTextColorByBackgroundColor(assistantBackground));

      html.append("<style>");
      html.append(":root { color-scheme: ");
      html.append((chatViewText.red == 255) ? "dark" : "light");
      html.append("; }");
      html.append("body { font: 14px \"Metropolis Regular\", \"Segoe UI\", \"Liberation Sans\", \".AppleSystemUIFont\", Verdana, Helvetica, sans-serif; margin: 0; padding: 10px; background-color: ");
      html.append(ColorConverter.rgbToCss(chatViewBackground));
      html.append("; color: ");
      html.append(ColorConverter.rgbToCss(chatViewText));
      html.append("; }");
      html.append("a { color: inherit; text-decoration: underline; }");
      html.append(".message { margin-bottom: 15px; display: flex; }");
      html.append(".user-message { justify-content: flex-end; }");
      html.append(".assistant-message { justify-content: flex-start; }");
      html.append(".bubble { max-width: 90%; padding: 8px 12px; border-radius: 8px; border: 1px solid; word-wrap: break-word; }");
      html.append(".user-bubble { background-color: ");
      html.append(ColorConverter.rgbToCss(userBackground));
      html.append("; color: ");
      html.append(ColorConverter.rgbToCss(ColorConverter.selectTextColorByBackgroundColor(userBackground)));
      html.append("; border-color: ");
      html.append(ColorConverter.rgbToCss(ThemeEngine.getForegroundColor("AiAssistant.UserMessage").getRGB()));
      html.append("; }");
      html.append(".assistant-bubble { background-color: ");
      html.append(ColorConverter.rgbToCss(assistantBackground));
      html.append("; color: ");
      html.append(assistantText);
      html.append("; border-color: ");
      html.append(ColorConverter.rgbToCss(ThemeEngine.getForegroundColor("AiAssistant.AssistantMessage").getRGB()));
      html.append("; }");
      html.append(".sender { font-size: 12px; margin-bottom: 5px; opacity: 0.7; }");
      // Question card styles
      html.append(".question-card { background-color: ");
      html.append(ColorConverter.rgbToCss(assistantBackground));
      html.append("; color: ");
      html.append(assistantText);
      html.append("; border: 2px solid #0d6efd; border-radius: 12px; padding: 16px; margin: 15px 0; max-width: 80%; }");
      html.append(".question-header { font-weight: bold; margin-bottom: 10px; font-size: 13px; }");
      html.append(".question-text { margin-bottom: 12px; }");
      html.append(".question-context { background-color: rgba(127, 127, 127, 0.15); padding: 8px 12px; border-radius: 4px; font-family: monospace; margin-bottom: 12px; white-space: pre-wrap; }");
      html.append(".question-buttons { display: flex; gap: 10px; margin-bottom: 8px; }");
      html.append(".question-btn { padding: 8px 20px; border: none; border-radius: 6px; cursor: pointer; font-weight: 500; font-size: 14px; }");
      html.append(".question-btn-positive { background-color: #198754; color: white; }");
      html.append(".question-btn-positive:hover { background-color: #157347; }");
      html.append(".question-btn-negative { background-color: #dc3545; color: white; }");
      html.append(".question-btn-negative:hover { background-color: #bb2d3b; }");
      html.append(".question-btn-option { background-color: #0d6efd; color: white; display: block; width: 100%; text-align: left; margin-bottom: 5px; }");
      html.append(".question-btn-option:hover { background-color: #0b5ed7; }");
      html.append(".question-timer { font-size: 12px; opacity: 0.7; }");
      html.append(".question-answered { opacity: 0.6; }");
      html.append(".question-answered .question-timer { opacity: 1; }");
      html.append(".question-answered .question-buttons { display: none; }");
      html.append(".question-btn:disabled { opacity: 0.5; cursor: not-allowed; }");
      // Tool call status styles
      html.append(".function-status { display: flex; align-items: center; gap: 8px; opacity: 0.7; }");
      html.append(".function-spinner { width: 16px; height: 16px; animation: spin 1s linear infinite; }");
      html.append("@keyframes spin { from { transform: rotate(0deg); } to { transform: rotate(360deg); } }");
      html.append("</style>");
      html.append("<script>");
      html.append("var questionTimers = {};");
      html.append("var answeredQuestions = {};");
      html.append("function answerQuestion(questionId, positive, selectedOption) {");
      html.append("  if (answeredQuestions[questionId]) return;");  // Prevent double-click
      html.append("  answeredQuestions[questionId] = true;");
      html.append("  if (questionTimers[questionId]) { clearInterval(questionTimers[questionId]); delete questionTimers[questionId]; }");
      html.append("  var card = document.getElementById('question_' + questionId);");
      html.append("  if (card) {");
      html.append("    card.classList.add('question-answered');");
      html.append("    var buttons = card.querySelectorAll('button');");
      html.append("    buttons.forEach(function(btn) { btn.disabled = true; });");
      html.append("    var timer = card.querySelector('.question-timer');");
      html.append("    if (timer) { timer.textContent = 'Answered'; }");
      html.append("  }");
      html.append("  window.javaCallback(questionId, positive, selectedOption);");
      html.append("}");
      // Countdown is derived from an absolute deadline (milliseconds since epoch) so that throttled timers
      // or page reloads do not drift it; expiry itself is enforced on the Java side, here it only disables the card
      html.append("function startQuestionTimer(questionId, deadline) {");
      html.append("  if (questionTimers[questionId] || answeredQuestions[questionId]) return;");  // Prevent duplicate timers
      html.append("  var timerEl = document.getElementById('timer_' + questionId);");
      html.append("  if (!timerEl) return;");
      html.append("  function updateTimer() {");
      html.append("    var remaining = Math.max(0, Math.ceil((deadline - Date.now()) / 1000));");
      html.append("    var mins = Math.floor(remaining / 60);");
      html.append("    var secs = remaining % 60;");
      html.append("    timerEl.textContent = mins + ':' + (secs < 10 ? '0' : '') + secs;");
      html.append("    if (remaining <= 0) {");
      html.append("      clearInterval(questionTimers[questionId]);");
      html.append("      delete questionTimers[questionId];");
      html.append("      answeredQuestions[questionId] = true;");
      html.append("      var card = document.getElementById('question_' + questionId);");
      html.append("      if (card) {");
      html.append("        card.classList.add('question-answered');");
      html.append("        card.querySelectorAll('button').forEach(function(btn) { btn.disabled = true; });");
      html.append("        var timer = card.querySelector('.question-timer');");
      html.append("        if (timer) { timer.textContent = 'Expired'; }");
      html.append("      }");
      html.append("    }");
      html.append("  }");
      html.append("  updateTimer();");
      html.append("  questionTimers[questionId] = setInterval(updateTimer, 1000);");
      html.append("}");
      html.append("</script>");
      html.append("</head><body>");
      html.append("<div id='chat-container'>");
      return html.toString();
   }

   /**
    * Create widget content
    */
   private void createContent()
   {
      GridLayout layout = new GridLayout();
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.verticalSpacing = 0;
      setLayout(layout);

      // Create browser for chat display
      chatBrowser = WidgetHelper.createBrowser(this, SWT.NONE, null);
      if (chatBrowser != null)
      {
         chatBrowser.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
         chatBrowser.addProgressListener(new ProgressListener() {
            @Override
            public void completed(ProgressEvent event)
            {
               chatBrowser.execute("window.scrollTo(0, document.body.scrollHeight);");
            }

            @Override
            public void changed(ProgressEvent event)
            {
            }
         });

         // Create BrowserFunction for JS-to-Java callback
         new BrowserFunction(chatBrowser, "javaCallback") {
            @Override
            public Object function(Object[] arguments)
            {
               if (arguments.length >= 3)
               {
                  long questionId = ((Number)arguments[0]).longValue();
                  boolean positive = (Boolean)arguments[1];
                  int selectedOption = ((Number)arguments[2]).intValue();
                  handleQuestionResponse(questionId, positive, selectedOption);
               }
               return null;
            }
         };

         addWelcomeMessage();
         updateBrowserContent();
      }
      else
      {
         Label errorMessage = new Label(this, SWT.CENTER | SWT.WRAP);
         errorMessage.setText(i18n.tr("AI assistant is not available because embedded web browser component cannot be created on this system"));
         errorMessage.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, true));
      }

      Label separator = new Label(this, SWT.SEPARATOR | SWT.HORIZONTAL);
      separator.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Composite commandArea = new Composite(this, SWT.NONE);
      layout = new GridLayout();
      layout.marginHeight = 8;
      layout.numColumns = 2;
      commandArea.setLayout(layout);
      commandArea.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, false));

      Composite contextUsageArea = new Composite(commandArea, SWT.NONE);
      layout = new GridLayout();
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.numColumns = 2;
      contextUsageArea.setLayout(layout);
      contextUsageArea.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false, 2, 1));

      contextUsageGauge = new ProgressBar(contextUsageArea, SWT.NONE);
      contextUsageGauge.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      contextUsageGauge.setMinimum(0);
      contextUsageGauge.setMaximum(100);
      contextUsageGauge.setSelection(0);

      contextUsageLabel = new Label(contextUsageArea, SWT.RIGHT);
      contextUsageLabel.setLayoutData(new GridData(SWT.RIGHT, SWT.CENTER, false, false));

      chatInput = new Text(commandArea, SWT.NONE);
      chatInput.setMessage(i18n.tr("Write a message..."));
      chatInput.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      chatInput.setEnabled(false); // Disable input until chat creation confirmation is received
      chatInput.addKeyListener(new KeyListener() {
         @Override
         public void keyReleased(KeyEvent e)
         {
         }

         @Override
         public void keyPressed(KeyEvent e)
         {
            if (e.keyCode == 13)
               sendQuery();
         }
      });

      commandArea.setBackground(chatInput.getBackground());
      contextUsageArea.setBackground(commandArea.getBackground());
      contextUsageGauge.setBackground(contextUsageArea.getBackground());
      contextUsageLabel.setBackground(contextUsageArea.getBackground());

      if (withContext)
      {
         Composite contextArea = new Composite(commandArea, SWT.NONE);
         contextArea.setBackground(commandArea.getBackground());
         layout = new GridLayout();
         layout.marginHeight = 0;
         layout.marginWidth = 0;
         layout.numColumns = 2;
         contextArea.setLayout(layout);
         contextArea.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false, 2, 1));
         contextArea.moveAbove(contextUsageArea);

         Label contextLabel = new Label(contextArea, SWT.NONE);
         contextLabel.setBackground(commandArea.getBackground());
         contextLabel.setText(i18n.tr("Context:"));
         contextLabel.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

         contextName = new CLabel(contextArea, SWT.LEFT);
         contextName.setBackground(commandArea.getBackground());
         contextName.setText(i18n.tr("None"));
         contextName.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      }

      Label sendButton = new Label(commandArea, SWT.NONE);
      sendButton.setImage(SharedIcons.IMG_SEND);
      sendButton.setToolTipText(i18n.tr("Send"));
      sendButton.setLayoutData(new GridData(SWT.CENTER, SWT.CENTER, false, false));
      sendButton.setBackground(commandArea.getBackground());
      sendButton.addMouseListener(new MouseAdapter() {
         @Override
         public void mouseUp(MouseEvent e)
         {
            sendQuery();
         }
      });
   }

   /**
    * Create chat session on the server
    *
    * @param focusInput true to set focus to input field after creation
    */
   public void createChatSession(final boolean focusInput)
   {
      if (chatBrowser == null)
         return; // Chat cannot be used without browser widget, input will stay disabled

      Job job = new Job(i18n.tr("Creating AI assistant chat"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            chatId = session.createAiAssistantChat(boundIncidentId);
            runInUIThread(() -> {
               fireChatChanged();
               chatInput.setEnabled(true);
               if (focusInput)
                  chatInput.setFocus();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot create AI assistant chat");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * @see org.netxms.client.SessionListener#notificationHandler(org.netxms.client.SessionNotification)
    */
   @Override
   public void notificationHandler(SessionNotification n)
   {
      if (n.getSubCode() != chatId)
         return;

      if (n.getCode() == SessionNotification.AI_CHAT_DELETED)
      {
         // Current chat was deleted from chat history (possibly in another session)
         final long deletedChatId = n.getSubCode();
         getDisplay().asyncExec(() -> {
            if (!isDisposed() && (chatId == deletedChatId))
               startNewChat();
         });
      }
      else if (n.getCode() == SessionNotification.AI_QUESTION)
      {
         getDisplay().asyncExec(() -> displayQuestion((AiQuestion)n.getObject()));
      }
      else if (n.getCode() == SessionNotification.AI_TOOL_CALL)
      {
         getDisplay().asyncExec(() -> {
            AiToolCall toolCall = (AiToolCall)n.getObject();
            if (toolCall.getContextUsage() != null)
               updateContextUsage(toolCall.getContextUsage());
            updateToolStatus(toolCall);
         });
      }
   }

   /**
    * Update the "Thinking..." message to show current tool being executed with a spinner icon
    *
    * @param toolCall tool call information
    */
   private void updateToolStatus(AiToolCall toolCall)
   {
      if (currentMessageId == null)
         return;

      // Build HTML with spinner SVG and tool name
      String spinnerSvg = "<svg class='function-spinner' viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2'>" +
                          "<circle cx='12' cy='12' r='10' stroke-opacity='0.25'/>" +
                          "<path d='M12 2a10 10 0 0 1 10 10' stroke-linecap='round'/>" +
                          "</svg>";
      String statusHtml = "<div class='function-status'>" + spinnerSvg +
                          "<span>" + escapeHtml(toolCall.getDisplayName()) + "...</span></div>";

      // Update directly in HTML content (bypass markdown processing for status messages)
      String currentContent = chatContent.toString();
      String searchPattern = "id='" + currentMessageId + "'>";
      int startPos = currentContent.indexOf(searchPattern);

      if (startPos != -1)
      {
         int contentStart = currentContent.indexOf("</div>", startPos) + 6; // After sender div
         int contentEnd = currentContent.indexOf("</div></div>", contentStart);

         if (contentEnd != -1)
         {
            chatContent.replace(contentStart, contentEnd, statusHtml);
            updateBrowserContent();
         }
      }
   }

   /**
    * Send query to the server
    */
   private void sendQuery()
   {
      final String message = chatInput.getText().trim();
      chatInput.setText("");
      if (message.isEmpty())
         return;

      addUserMessage(message);
      chatInput.setEnabled(false);
      currentMessageId = addThinkingMessage();
      final long requestChatId = chatId;
      final int requestGeneration = displayGeneration;
      final String fullContext = buildContextString();
      String currentContext = fullContext;
      if ((currentContext != null) && currentContext.equals(lastSentContext))
      {
         currentContext = null; // Context did not change since last query, no need to send it again
      }
      else
      {
         lastSentContext = currentContext;
      }
      final String contextString = currentContext;
      Job job = new Job(i18n.tr("Processing AI assistant query"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               AiChatResponse r;
               try
               {
                  r = session.updateAiAssistantChat(requestChatId, message, contextString);
               }
               catch(NXCException e)
               {
                  if (e.getErrorCode() != RCC.INVALID_CHAT_ID)
                     throw e;

                  // Chat does not exist on server anymore (server was restarted before first request in this chat, or chat was deleted),
                  // continue in new chat
                  logger.info("AI assistant chat " + requestChatId + " does not exist on server, sending message to new chat");
                  long newChatId = session.createAiAssistantChat(boundIncidentId);
                  if (chatId == requestChatId)
                  {
                     chatId = newChatId;
                     runInUIThread(() -> fireChatChanged());
                  }
                  r = session.updateAiAssistantChat(newChatId, message, fullContext);
               }
               final AiChatResponse response = r;
               runInUIThread(() -> {
                  if (isDisposed() || (displayGeneration != requestGeneration))
                     return;
                  updateMessage(currentMessageId, response.getText());
                  currentMessageId = null;
                  updateContextUsage(response.getContextUsage());
               });
            }
            catch(Exception e)
            {
               runInUIThread(() -> {
                  if (isDisposed() || (displayGeneration != requestGeneration))
                     return;
                  updateMessage(currentMessageId, "Error: " + getErrorMessage());
                  currentMessageId = null;
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot get response from AI assistant");
         }

         /**
          * @see org.netxms.nxmc.base.jobs.Job#jobFinalize()
          */
         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> {
               if (isDisposed() || (displayGeneration != requestGeneration))
                  return;
               chatInput.setEnabled(true);
               chatInput.setFocus();
            });
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Add user message to the chat
    */
   private void addUserMessage(String message)
   {
      addMessage(message, true, null);
   }

   /**
    * Add assistant message to the chat
    */
   private String addAssistantMessage(String message)
   {
      String messageId = "msg_" + System.currentTimeMillis();
      addMessage(message, false, messageId);
      return messageId;
   }

   /**
    * Add "Thinking..." message with spinner animation
    *
    * @return message ID for later updates
    */
   private String addThinkingMessage()
   {
      String messageId = "msg_" + System.currentTimeMillis();

      // Build HTML with spinner SVG
      String spinnerSvg = "<svg class='function-spinner' viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2'>" +
                          "<circle cx='12' cy='12' r='10' stroke-opacity='0.25'/>" +
                          "<path d='M12 2a10 10 0 0 1 10 10' stroke-linecap='round'/>" +
                          "</svg>";
      String thinkingHtml = "<div class='function-status'>" + spinnerSvg +
                            "<span>" + i18n.tr("Thinking...") + "</span></div>";

      // Track message for export
      messages.add(new ChatMessage(false, i18n.tr("Thinking...")));

      String messageHtml = "<div class='message assistant-message'>" +
                           "<div class='bubble assistant-bubble' id='" + messageId + "'>" +
                           "<div class='sender'>" + i18n.tr("AI Assistant") + "</div>" +
                           thinkingHtml +
                           "</div></div>";

      chatContent.append(messageHtml);

      updateBrowserContent();
      return messageId;
   }

   /**
    * Add a message to the chat
    *
    * @param message the message text
    * @param isUser true if this is a user message, false for assistant
    * @param messageId unique identifier for the message (null for user messages)
    */
   private void addMessage(String message, boolean isUser, String messageId)
   {
      // Track message for export
      messages.add(new ChatMessage(isUser, message));

      insertMessageHtml(prepareMessageText(message), isUser, messageId);
   }

   /**
    * Insert message bubble into the chat content
    *
    * @param escapedMessage message text already prepared for HTML display
    * @param isUser true if this is a user message, false for assistant
    * @param messageId unique identifier for the message (null for user messages)
    */
   private void insertMessageHtml(String escapedMessage, boolean isUser, String messageId)
   {
      chatContent.append(buildMessageHtml(escapedMessage, isUser, messageId));
      updateBrowserContent();
   }

   /**
    * Build HTML for message bubble
    *
    * @param escapedMessage message text already prepared for HTML display
    * @param isUser true if this is a user message, false for assistant
    * @param messageId unique identifier for the message (null for user messages)
    * @return HTML for message bubble
    */
   private String buildMessageHtml(String escapedMessage, boolean isUser, String messageId)
   {
      String messageClass = isUser ? "user-message" : "assistant-message";
      String bubbleClass = isUser ? "user-bubble" : "assistant-bubble";
      String sender = isUser ? i18n.tr("User") : i18n.tr("AI Assistant");
      String id = messageId != null ? " id='" + messageId + "'" : "";
      return "<div class='message " + messageClass + "'>" +
             "<div class='bubble " + bubbleClass + "'" + id + ">" +
             "<div class='sender'>" + sender + "</div>" +
             escapedMessage +
             "</div></div>";
   }

   /**
    * Update existing message in the chat
    *
    * @param messageId ID of the message to update
    * @param newText new text content
    */
   private void updateMessage(String messageId, String newText)
   {
      // Update the last assistant message in the list (replaces "Thinking..." placeholder)
      if (!messages.isEmpty())
      {
         ChatMessage lastMessage = messages.get(messages.size() - 1);
         if (!lastMessage.isUser)
         {
            messages.set(messages.size() - 1, new ChatMessage(false, newText));
         }
      }

      String escapedMessage = prepareMessageText(newText);
      String currentContent = chatContent.toString();

      // Find the message by ID and replace its content
      String searchPattern = "id='" + messageId + "'>";
      int startPos = currentContent.indexOf(searchPattern);

      // If original message was removed (due to question interruption), try current thinking message
      if (startPos == -1 && currentMessageId != null && !currentMessageId.equals(messageId))
      {
         searchPattern = "id='" + currentMessageId + "'>";
         startPos = currentContent.indexOf(searchPattern);
      }

      if (startPos != -1)
      {
         int contentStart = currentContent.indexOf("</div>", startPos) + 6; // After sender div
         int contentEnd = currentContent.indexOf("</div></div>", contentStart);

         if (contentEnd != -1)
         {
            // Replace the old content
            chatContent.replace(contentStart, contentEnd, escapedMessage);
            updateBrowserContent();
            return;
         }
      }

      // Target message is gone (thinking placeholder removed by a question card and not restored),
      // append as new assistant message so the text is not lost; export list is already updated above
      insertMessageHtml(escapedMessage, false, messageId);
   }

   /**
    * Remove a message from the chat
    *
    * @param messageId ID of the message to remove
    */
   private void removeMessage(String messageId)
   {
      String currentContent = chatContent.toString();

      // Find the outer message div containing the bubble with given ID
      String searchPattern = "id='" + messageId + "'>";
      int bubbleStart = currentContent.indexOf(searchPattern);
      if (bubbleStart != -1)
      {
         // Find the start of outer message div (search backwards for "<div class='message")
         int messageStart = currentContent.lastIndexOf("<div class='message", bubbleStart);
         if (messageStart != -1)
         {
            // Find the end of the outer message div (two closing </div>s after bubble)
            int messageEnd = currentContent.indexOf("</div></div>", bubbleStart);
            if (messageEnd != -1)
            {
               messageEnd += 12; // Include "</div></div>"
               chatContent.delete(messageStart, messageEnd);
            }
         }
      }
   }

   /**
    * Update browser content with current chat HTML
    */
   private void updateBrowserContent()
   {
      if (chatBrowser != null)
         chatBrowser.setText(createPageHeader() + chatContent + "</div></body></html>");
   }

   /**
    * Prepare message text for HTML display
    */
   private String prepareMessageText(String text)
   {
      String html;
      try
      {
         Parser parser = Parser.builder().extensions(extensions).build();
         Node document = parser.parse(text);
         // Raw HTML in message is shown as text; URLs of links and images with schemes other than http, https, mailto and data are dropped
         HtmlRenderer renderer = HtmlRenderer.builder().extensions(extensions).escapeHtml(true).sanitizeUrls(true).build();
         html = renderer.render(document);
      }
      catch(Exception e)
      {
         logger.error("Exception in Markdown renderer", e);
         html = "<div class=\"notification notification-error\">Markdown rendering error</div><div>Original document source:</div><code>" + escapeHtml(text) +
               "</code>";
      }
      return html;
   }

   /**
    * Escape HTML special characters in text.
    *
    * @param text text to escape
    * @return escaped text
    */
   private static String escapeHtml(String text)
   {
      return text.replace("&", "&amp;")
                 .replace("<", "&lt;")
                 .replace(">", "&gt;")
                 .replace("\"", "&quot;")
                 .replace("'", "&#x27;")
                 .replace("\n", "<br>");
   }

   /**
    * Add welcome message to the chat
    */
   private void addWelcomeMessage()
   {
      addAssistantMessage(i18n.tr("Hello! I can help you with setting up your monitoring environment, day-to-day operations, and analyzing problems. Feel free to ask any questions!"));
   }

   /**
    * Remove all messages from chat display. Responses and questions related to earlier requests are discarded after that.
    */
   private void resetDisplay()
   {
      displayGeneration++;
      chatContent.setLength(0);
      messages.clear();
      pendingQuestion = null;
      currentMessageId = null;
      lastSentContext = null; // Force context resend on next query
      updateContextUsage(null);
   }

   /**
    * Update context window usage indicator.
    *
    * @param usage context window usage (null to clear indicator)
    */
   private void updateContextUsage(AiContextUsage usage)
   {
      if (contextUsageLabel.isDisposed())
         return;

      if (usage == null)
      {
         contextUsageLabel.setText("");
         contextUsageLabel.setToolTipText(null);
         contextUsageLabel.setForeground(null);
         contextUsageGauge.setSelection(0);
      }
      else if (usage.isWindowKnown())
      {
         int percentage = usage.getUsagePercentage();
         contextUsageLabel.setText(Integer.toString(percentage) + "%");
         contextUsageLabel.setToolTipText(i18n.tr("Context window usage: {0} of {1} tokens", formatTokenCount(usage.getTokens()), formatTokenCount(usage.getWindow())));
         if (percentage >= 90)
            contextUsageLabel.setForeground(StatusDisplayInfo.getStatusTextColor(ObjectStatus.CRITICAL));
         else if (percentage >= 75)
            contextUsageLabel.setForeground(StatusDisplayInfo.getStatusTextColor(ObjectStatus.MAJOR));
         else
            contextUsageLabel.setForeground(null);
         contextUsageGauge.setSelection(percentage);
      }
      else
      {
         contextUsageLabel.setText(formatTokenCount(usage.getTokens()));
         contextUsageLabel.setToolTipText(i18n.tr("Context window usage: {0} tokens (context window size of the model is unknown)", formatTokenCount(usage.getTokens())));
         contextUsageLabel.setForeground(null);
         contextUsageGauge.setSelection(0);
      }
      contextUsageLabel.getParent().layout(true, true);
   }

   /**
    * Format token count in compact form (1234 -> 1.2k, 1234567 -> 1.2M).
    *
    * @param tokens token count
    * @return formatted token count
    */
   private static String formatTokenCount(long tokens)
   {
      if (tokens < 1000)
         return Long.toString(tokens);
      if (tokens < 1000000)
         return String.format("%.1fk", tokens / 1000.0);
      return String.format("%.1fM", tokens / 1000000.0);
   }

   /**
    * Start new chat. Current chat stays in chat history if any requests were made in it, otherwise it is kept for reuse.
    */
   public void startNewChat()
   {
      if (chatBrowser == null)
         return;

      if (!hasMessagesToExport() && (currentMessageId == null))
      {
         chatInput.setFocus();
         return;
      }

      new Job(i18n.tr("Creating AI assistant chat"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final long newChatId = session.createAiAssistantChat(boundIncidentId);
            runInUIThread(() -> {
               if (isDisposed())
                  return;
               chatId = newChatId;
               fireChatChanged();
               resetDisplay();
               addWelcomeMessage();
               chatInput.setEnabled(true);
               chatInput.setFocus();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot create AI assistant chat");
         }
      }.start();
   }

   /**
    * Open saved chat and show its history. New messages continue this chat.
    *
    * @param savedChatId ID of saved chat
    */
   public void openChat(final long savedChatId)
   {
      if (chatBrowser == null)
         return;

      new Job(i18n.tr("Loading AI assistant chat"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final AiChatHistory history = session.getAiAssistantChatHistory(savedChatId);
            runInUIThread(() -> {
               if (isDisposed())
                  return;
               chatId = savedChatId;
               fireChatChanged();
               resetDisplay();
               for(AiChatHistory.Message m : history.getMessages())
               {
                  messages.add(new ChatMessage(m.isPrompt(), m.getText(), m.getTimestamp().getTime()));
                  chatContent.append(buildMessageHtml(prepareMessageText(m.getText()), m.isPrompt(), m.isPrompt() ? null : "msg_h" + messages.size()));
               }
               updateBrowserContent();
               updateContextUsage(history.getInfo().getContextUsage());
               chatInput.setEnabled(true);
               chatInput.setFocus();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load AI assistant chat");
         }
      }.start();
   }

   /**
    * Set listener called (in UI thread) when this widget switches to another chat. Listener receives ID of new current chat.
    *
    * @param listener chat change listener (null to remove)
    */
   public void setChatChangeListener(LongConsumer listener)
   {
      chatChangeListener = listener;
   }

   /**
    * Notify chat change listener about change of current chat
    */
   private void fireChatChanged()
   {
      if ((chatChangeListener != null) && !isDisposed())
         chatChangeListener.accept(chatId);
   }

   /**
    * Show chat history dialog and open selected chat
    */
   public void showChatHistory()
   {
      AiChatHistoryDialog dlg = new AiChatHistoryDialog(getShell(), boundIncidentId);
      if ((dlg.open() == Window.OK) && (dlg.getSelectedChatId() != chatId))
         openChat(dlg.getSelectedChatId());
   }

   /**
    * Display a question from the AI assistant
    *
    * @param question the question to display
    */
   private void displayQuestion(AiQuestion question)
   {
      pendingQuestion = question;
      chatInput.setEnabled(false);

      // Remove "Thinking..." message if present
      if (currentMessageId != null)
      {
         removeMessage(currentMessageId);
      }

      StringBuilder html = new StringBuilder();
      html.append("<div class='question-card' id='question_").append(question.getId()).append("'>");
      html.append("<div class='question-header'>AI assistant is asking:</div>");
      html.append("<div class='question-text'>").append(escapeHtml(question.getText())).append("</div>");

      String context = question.getContext();
      if (context != null && !context.isEmpty())
      {
         html.append("<div class='question-context'>").append(escapeHtml(context)).append("</div>");
      }

      html.append("<div class='question-buttons'>");
      if (question.isMultipleChoice())
      {
         List<String> options = question.getOptions();
         for (int i = 0; i < options.size(); i++)
         {
            html.append("<button class='question-btn question-btn-option' onclick='answerQuestion(")
                .append(question.getId()).append(", true, ").append(i).append(")'>")
                .append(escapeHtml(options.get(i))).append("</button>");
         }
      }
      else
      {
         html.append("<button class='question-btn question-btn-positive' onclick='answerQuestion(")
             .append(question.getId()).append(", true, -1)'>")
             .append(question.getPositiveLabel()).append("</button>");
         html.append("<button class='question-btn question-btn-negative' onclick='answerQuestion(")
             .append(question.getId()).append(", false, -1)'>")
             .append(question.getNegativeLabel()).append("</button>");
      }
      html.append("</div>");

      html.append("<div class='question-timer'>Expires in <span id='timer_")
          .append(question.getId()).append("'>").append(question.getTimeoutSeconds() / 60)
          .append(":").append(String.format("%02d", question.getTimeoutSeconds() % 60)).append("</span></div>");
      html.append("</div>");

      // Add inline script to start timer when page loads. The deadline is fixed here, so re-rendering
      // the chat content later restarts the countdown from the same point in time.
      final long questionId = question.getId();
      final long timeoutMs = question.getTimeoutSeconds() * 1000L;
      final long deadline = System.currentTimeMillis() + timeoutMs;
      html.append("<script>startQuestionTimer(").append(questionId).append(", ").append(deadline).append(");</script>");

      chatContent.append(html);

      updateBrowserContent();

      getDisplay().timerExec((int)timeoutMs, () -> expireQuestion(questionId));
   }

   /**
    * Handle question expiration. Server side drops answers received after the timeout, so the
    * question is closed locally without sending a response.
    *
    * @param questionId ID of expired question
    */
   private void expireQuestion(long questionId)
   {
      if (isDisposed() || (pendingQuestion == null) || (pendingQuestion.getId() != questionId))
         return;

      pendingQuestion = null;
      markQuestionAnswered(questionId, "Expired");

      // Add "Thinking..." message back while waiting for model's final response
      if (currentMessageId != null)
      {
         currentMessageId = addThinkingMessage();
      }
      updateBrowserContent();
   }

   /**
    * Handle user response to a question
    *
    * @param questionId question ID
    * @param positive true for positive response
    * @param selectedOption selected option for multiple choice (-1 for binary)
    */
   private void handleQuestionResponse(long questionId, boolean positive, int selectedOption)
   {
      if (pendingQuestion == null || pendingQuestion.getId() != questionId)
      {
         logger.warn("Received response for unknown question: " + questionId);
         return;
      }

      final AiQuestion question = pendingQuestion;
      pendingQuestion = null;

      // Mark question as answered in the HTML content
      markQuestionAnswered(questionId, "Answered");

      // Add "Thinking..." message back while waiting for model's final response
      if (currentMessageId != null)
      {
         currentMessageId = addThinkingMessage();
      }

      Job job = new Job(i18n.tr("Sending response to AI assistant"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.answerAiQuestion(chatId, question.getId(), positive, selectedOption);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot send response to AI assistant");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Mark a question as closed in the HTML content
    *
    * @param questionId the question ID to mark as closed
    * @param label text replacing the countdown ("Answered", "Expired")
    */
   private void markQuestionAnswered(long questionId, String label)
   {
      String currentContent = chatContent.toString();

      // Find the question card and add the answered class
      String searchPattern = "id='question_" + questionId + "'";
      int cardStart = currentContent.indexOf(searchPattern);
      if (cardStart == -1)
         return;

      // Find the class attribute of the question-card div
      int divStart = currentContent.lastIndexOf("<div class='question-card'", cardStart);
      if (divStart == -1)
         return;

      // Replace the class to include question-answered
      String oldClass = "<div class='question-card'";
      String newClass = "<div class='question-card question-answered'";
      int classPos = currentContent.indexOf(oldClass, divStart);
      if (classPos != -1 && classPos < cardStart + 50)
      {
         chatContent.replace(classPos, classPos + oldClass.length(), newClass);
      }

      // Replace countdown with given label
      currentContent = chatContent.toString();
      String timerSearch = "id='timer_" + questionId + "'>";
      int timerStart = currentContent.indexOf(timerSearch);
      if (timerStart != -1)
      {
         int timerTextStart = timerStart + timerSearch.length();
         int timerTextEnd = currentContent.indexOf("</span>", timerTextStart);
         if (timerTextEnd != -1)
         {
            // Find the parent div with class question-timer and replace entire content
            int timerDivStart = currentContent.lastIndexOf("<div class='question-timer'>", timerStart);
            int timerDivEnd = currentContent.indexOf("</div>", timerStart);
            if (timerDivStart != -1 && timerDivEnd != -1)
            {
               chatContent.replace(timerDivStart, timerDivEnd + 6, "<div class='question-timer'>" + label + "</div>");
            }
         }
      }
   }

   /**
    * Get the chat input control
    *
    * @return chat input text control
    */
   public Text getChatInput()
   {
      return chatInput;
   }

   /**
    * Get the chat ID
    *
    * @return chat ID
    */
   public long getChatId()
   {
      return chatId;
   }

   /**
    * @see org.eclipse.swt.widgets.Composite#setFocus()
    */
   @Override
   public boolean setFocus()
   {
      return chatInput.setFocus();
   }

   /**
    * Check if the chat has any messages to export (excluding the welcome message).
    *
    * @return true if there are messages to export
    */
   public boolean hasMessagesToExport()
   {
      return messages.size() > 1; // More than just the welcome message
   }

   /**
    * Export the conversation as Markdown.
    *
    * @return the conversation formatted as Markdown
    */
   public String exportAsMarkdown()
   {
      DateFormat dateFormat = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.MEDIUM);
      StringBuilder md = new StringBuilder();
      md.append("# AI Assistant Conversation\n");
      md.append("Exported: ").append(dateFormat.format(new Date())).append("\n\n");
      md.append("---\n\n");

      DateFormat df = DateFormatFactory.getDateTimeFormat();
      for (ChatMessage msg : messages)
      {
         String sender = msg.isUser ? "User" : "AI Assistant";
         md.append("**").append(sender).append(" at ").append(df.format(new Date(msg.timestamp))).append("**\n\n");
         md.append(msg.content).append("\n\n");
         md.append("---\n\n");
      }

      return md.toString();
   }

   /**
    * Set chat context.
    *
    * @param context new context object
    */
   public void setContext(Object context)
   {
      if (!withContext)
         return;

      this.context = context;
      if (context == null)
      {
         contextName.setText(i18n.tr("None"));
         contextName.setImage(null);
         return;
      }

      if (context instanceof AbstractObject)
      {
         AbstractObject object = (AbstractObject)context;
         contextName.setImage(objectLabelProvider.getImage(object));
         contextName.setText(object.getNameWithAlias());
         return;
      }

      if (context instanceof AiChatContext)
      {
         AiChatContext chatContext = (AiChatContext)context;
         ImageDescriptor image = chatContext.getContextImage();
         contextName.setImage((image != null) ? imageCache.create(image) : imageUnknownContext);
         contextName.setText(chatContext.getContextName());
         return;
      }

      contextName.setImage(imageUnknownContext);
      contextName.setText(context.toString());
   }

   /**
    * Build context string for sending to server.
    *
    * @return context string or null
    */
   private String buildContextString()
   {
      if (context == null)
         return null;

      if (context instanceof AbstractObject)
      {
         AbstractObject object = (AbstractObject)context;
         return "{\"type\":\"object\", \"object_name\":\"" + escapeForJson(object.getObjectName()) + "\", \"object_id\":" + object.getObjectId() + "}";
      }

      if (context instanceof AiChatContext)
         return ((AiChatContext)context).getContextAsJson();

      return context.toString();
   }

   /**
    * Escape text for JSON string.
    *
    * @param text text to escape
    * @return escaped text
    */
   private static String escapeForJson(String text)
   {
      return text.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n").replace("\r", "\\r");
   }
}
