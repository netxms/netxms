/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2023 Raden Solutions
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
package org.netxms.nxmc.base.widgets;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TreeMap;
import java.util.function.Consumer;
import org.eclipse.rap.json.JsonValue;
import org.eclipse.rap.rwt.widgets.BrowserCallback;
import org.eclipse.swt.SWT;
import org.eclipse.swt.browser.Browser;
import org.eclipse.swt.browser.ProgressAdapter;
import org.eclipse.swt.browser.ProgressEvent;
import org.eclipse.swt.events.DisposeEvent;
import org.eclipse.swt.events.DisposeListener;
import org.eclipse.swt.events.ModifyListener;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.layout.FillLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Display;
import org.eclipse.swt.widgets.Event;
import org.eclipse.swt.widgets.TypedListener;
import org.netxms.nxmc.base.widgets.helpers.LineStyleEvent;
import org.netxms.nxmc.base.widgets.helpers.LineStyleListener;
import org.netxms.nxmc.base.widgets.helpers.LineStyler;
import org.netxms.nxmc.base.widgets.helpers.StyleRange;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.tools.ColorCache;
import org.netxms.nxmc.tools.RefreshTimer;
import org.netxms.nxmc.tools.WidgetHelper;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * Read-only implementation of SWT StyledText control with compatible interface
 */
public class StyledText extends Composite
{
   private static final Logger logger = LoggerFactory.getLogger(StyledText.class);

   private static final String PAGE = "<html><head><style>::highlight(nxmc-find) { background-color: Highlight; color: HighlightText; }</style><script>" +
         ResourceManager.getResourceAsString("js/styledtext-find.js") + "</script></head><body><pre id=\"textArea\"></pre></body></html>";

   /**
    * Search mode for find()
    */
   public enum FindMode
   {
      INCREMENTAL, NEXT, PREVIOUS
   }

   /**
    * Find request waiting for the page to show the content it was made for
    */
   private static class FindRequest
   {
      final String text;
      final FindMode mode;
      final Consumer<Boolean> resultHandler;
      final int generation;
      final int length;
      boolean retried = false;
      boolean resetFirst = false;

      /**
       * Check if running this request clears the mark and the search position
       */
      boolean resets()
      {
         return resetFirst || text.isEmpty();
      }

      FindRequest(String text, FindMode mode, Consumer<Boolean> resultHandler, int generation, int length)
      {
         this.text = text;
         this.mode = mode;
         this.resultHandler = resultHandler;
         this.generation = generation;
         this.length = length;
      }
   }

   private final Browser textArea;
   private final RefreshTimer refreshTimer;
   private StringBuilder content = new StringBuilder();
   private List<Integer> lineOffsets = new ArrayList<>();
   private TreeMap<Integer, StyleRange> styleRanges = new TreeMap<>();
   private int writePosition = 0;
   private int contentGeneration = 0;
   private int sendingLength = 0;
   private int renderedGeneration = 0;
   private int renderedLength = 0;
   private boolean refreshContent = false;
   private boolean refreshInProgress = false;
   private boolean pageReady = false;
   private boolean findInProgress = false;
   private FindRequest pendingFind = null;
   private Set<LineStyleListener> lineStyleListeners = new HashSet<LineStyleListener>(0);
   private boolean scrollOnAppend = false;
   private boolean forceScroll = false;
   private LineStyler lineStyler = null;
   private ColorCache lineStylerColors = new ColorCache();

   /**
    * @param parent
    * @param style
    */
   public StyledText(Composite parent, int style)
   {
      super(parent, style);

      setLayout(new FillLayout());

      textArea = new Browser(this, SWT.NONE);
      textArea.setText(PAGE);
      textArea.addProgressListener(new ProgressAdapter() {
         @Override
         public void completed(ProgressEvent event)
         {
            pageReady = true;
            drainFind();
         }
      });

      refreshTimer = new RefreshTimer(200, this, new Runnable() {
         @Override
         public void run()
         {
            refresh();
         }
      });

      addDisposeListener(new DisposeListener() {
         @Override
         public void widgetDisposed(DisposeEvent e)
         {
            if (lineStyler != null)
               lineStyler.dispose();
         }
      });
   }

   /**
    * Add modify listener
    *
    * @param modifyListener
    */
   public void addModifyListener(ModifyListener modifyListener)
   {
      checkWidget();
      if (modifyListener == null)
         SWT.error(SWT.ERROR_NULL_ARGUMENT);
      addListener(SWT.Modify, new TypedListener(modifyListener));
   }

   /**
    * Remove modify listener
    *
    * @param modifyListener remove modify listener
    */
   public void removeModifyListener(ModifyListener modifyListener)
   {
      checkWidget();
      if (modifyListener == null)
         SWT.error(SWT.ERROR_NULL_ARGUMENT);
      removeListener(SWT.Modify, modifyListener);
   }

   /**
    * Create modification event and notify listeners
    *
    * @param text updated text
    */
   private void notifyModification(String text)
   {
      Event event = new Event();
      event.start = 0;
      event.end = getCharCount();
      event.text = text;
      event.doit = true;
      notifyListeners(SWT.Modify, event);
   }

   /**
    * Set widget text
    *
    * @param text new text
    */
   public void setText(String text)
   {
      checkWidget();
      styleRanges.clear();
      lineOffsets.clear();
      content = new StringBuilder(text);
      writePosition = 0;
      refreshContent = true;
      contentGeneration++;
      fireLineStyleListeners(0);
      refreshTimer.execute();
      notifyModification(text);
   }

   /**
    * Append string to widget
    * @param text
    */
   public void append(String text)
   {
      checkWidget();
      int pos = content.length();
      content.append(text);
      int lineStart = lineOffsets.isEmpty() ? 0 : lineOffsets.get(lineOffsets.size() - 1);
      if ((lineStyler != null) && (lineStart < pos))
      {
         // Line styler works on complete lines, so style last line again from its start
         boolean restyled = hasRenderedStyles(lineStart);
         styleRanges.tailMap(lineStart, true).clear();
         fireLineStyleListeners(lineStart);
         if (restyled || hasRenderedStyles(lineStart))
         {
            refreshContent = true;
            contentGeneration++;
         }
      }
      else
      {
         fireLineStyleListeners(pos);
      }
      refreshTimer.execute();
      notifyModification(text);
   }

   /**
    * Replace given text range with new content.
    *
    * @param start start offset
    * @param length length of text to be replaced
    * @param text new content
    */
   public void replaceTextRange(int start, int length, String text)
   {
      checkWidget();

      if (start >= content.length())
         return;

      if (start + length > content.length())
         length = content.length() - start;

      content.replace(start, start + length, text);
      styleRanges.clear();
      lineOffsets.clear();
      writePosition = 0;
      refreshContent = true;
      contentGeneration++;
      fireLineStyleListeners(0);
      refreshTimer.execute();
      notifyModification(text);
   }

   /** Set style for specific range of text
    * @param range
    */
   public void setStyleRange(StyleRange range)
   {
      checkWidget();
      if ((range.start < 0) || (range.start >= content.length()) || (range.length == 0))
         return;
      styleRanges.put(range.start, range);
      if (hasRenderedStyles(range.start))
      {
         refreshContent = true;
         contentGeneration++;
      }
      refreshTimer.execute();
   }

   /**
    * Check if there are style ranges at or after given position that start within text already sent to the page.
    *
    * @param startPos start position
    * @return true if already sent text has to be rendered again to change these styles
    */
   private boolean hasRenderedStyles(int startPos)
   {
      Integer pos = styleRanges.ceilingKey(startPos);
      return (pos != null) && (pos < (refreshInProgress ? sendingLength : writePosition));
   }

   /**
    * @return Char count of text
    */
   public int getCharCount()
   {
      return content.length();
   }

   /**
   * @return
   */
   public Control getControl()
   {
     return textArea;
   }

   /**
    * @param background
    */
   public void setBackground(Color background)
   {
      textArea.setBackground(background);
   }

   /**
    * Set focus on widget
    */
   @Override
   public boolean setFocus()
   {
      return textArea.setFocus();
   }

   /**
    * @param scrollOnAppend
    */
   public void setScrollOnAppend(boolean scrollOnAppend)
   {
      this.scrollOnAppend = scrollOnAppend;
   }

   /**
    * Apply style range
    *
    * @param range
    * @param text
    */
   private String applyStyleRange(StyleRange range, String text)
   {
      if (range.hidden)
         return "";

      StringBuilder sb = new StringBuilder();
      sb.append("<span style=\"");
      if (range.foreground != null)
      {
         sb.append("color:rgb(");
         sb.append(range.foreground.getRed());
         sb.append(',');
         sb.append(range.foreground.getGreen());
         sb.append(',');
         sb.append(range.foreground.getBlue());
         sb.append(");");
      }
      if (range.background != null)
      {
         sb.append("background-color:rgb(");
         sb.append(range.background.getRed());
         sb.append(',');
         sb.append(range.background.getGreen());
         sb.append(',');
         sb.append(range.background.getBlue());
         sb.append(");");
      }
      if (range.fontStyle == SWT.BOLD)
      {
         sb.append("font-weight:bold;");
      }
      if (range.underline)
      {
         sb.append("text-decoration: underline;");
      }
      if (range.strikeout)
      {
         sb.append("text-decoration: line-through;");
      }
      sb.append("\">");
      sb.append(text);
      sb.append("</span>");
      return sb.toString();
   }

   /**
    * Apply style ranges starting at given position
    *
    * @param startPos
    * @return
    */
   private String applyStyleRanges(int startPos)
   {
      StringBuilder result = new StringBuilder();
      int currPos = startPos;
      for(StyleRange r : styleRanges.values())
      {
         if (r.start + r.length <= currPos)
            continue;

         if (currPos < r.start)
            result.append(WidgetHelper.escapeText(content.substring(currPos, r.start), true, true));
         result.append(applyStyleRange(r, WidgetHelper.escapeText(content.substring(r.start, r.start + r.length), true, true)));
         currPos = r.start + r.length;
      }
      result.append(WidgetHelper.escapeText(content.substring(currPos), true, true));
      return result.toString();
   }

   /**
    * refresh widget
    */
   private void refresh()
   {
      // Call to textArea.execute may call readAndDispatch() on Display
      // potentially causing recursive call of this method. In this case reschedule
      // refresh and return immediately.
      if (refreshInProgress || findInProgress)
      {
         refreshTimer.execute();
         return;
      }

      refreshInProgress = true;
      boolean success;
      try
      {
         StringBuilder js = new StringBuilder();
         if (refreshContent)
         {
            js.append("nxFind.reset();document.getElementById(\"textArea\").innerHTML='");
            js.append(applyStyleRanges(0));
            js.append("';");
         }
         else
         {
            js.append("nxFind.invalidate();document.getElementById(\"textArea\").insertAdjacentHTML('beforeend','");
            js.append(applyStyleRanges(writePosition));
            js.append("');");
         }
         if (scrollOnAppend || forceScroll)
            js.append("window.scrollTo(0, document.body.scrollHeight);");
         // Content can be updated while script is executing
         int generation = contentGeneration;
         sendingLength = content.length();
         success = textArea.execute(js.toString());
         if (success)
         {
            renderedGeneration = generation;
            renderedLength = sendingLength;
            if (generation == contentGeneration)
            {
               writePosition = sendingLength;
               refreshContent = false;
               forceScroll = false;
            }
            else
            {
               refreshTimer.execute();
            }
         }
      }
      catch (Exception e)
      {
         logger.error("Exception during StyledText content update", e);
         success = false;
      }
      refreshInProgress = false;

      if (!success)
         refreshTimer.execute();

      drainFind();
   }

   /**
    * Find given text, mark it and scroll to it. Only the latest request is kept while the widget is busy or the page does not
    * show the current content yet. Result handler is called with true if text was found (or text is empty, which clears the
    * mark). It is not called if the request was replaced by a newer one, if the find script failed twice, or if the widget
    * was disposed before the result arrived.
    *
    * @param text text to find (case-insensitive)
    * @param mode search mode
    * @param resultHandler result handler (can be null)
    */
   public void find(String text, FindMode mode, Consumer<Boolean> resultHandler)
   {
      checkWidget();
      FindRequest request = new FindRequest(text, mode, resultHandler, contentGeneration, content.length());
      request.resetFirst = (pendingFind != null) && pendingFind.resets();
      pendingFind = request;
      drainFind();
   }

   /**
    * Run pending find request if the page is ready and shows the content the request was made for.
    */
   private void drainFind()
   {
      if ((pendingFind == null) || isDisposed() || !pageReady || findInProgress || refreshInProgress)
         return;
      if ((renderedGeneration < pendingFind.generation) || ((renderedGeneration == pendingFind.generation) && (renderedLength < pendingFind.length)))
         return;

      final FindRequest request = pendingFind;
      pendingFind = null;
      findInProgress = true;

      // Browser accepts a new script only after the callback returns
      final Display display = getDisplay();
      String script = (request.resetFirst ? "nxFind.reset();" : "") + "return nxFind.find(" + JsonValue.valueOf(request.text).toString() + ",'" + request.mode.name().toLowerCase(Locale.ROOT) + "');";
      try
      {
         textArea.evaluate(script, new BrowserCallback() {
            @Override
            public void evaluationSucceeded(Object result)
            {
               display.asyncExec(() -> onFindCompleted(request, Boolean.TRUE.equals(result)));
            }

            @Override
            public void evaluationFailed(Exception exception)
            {
               display.asyncExec(() -> onFindFailed(request));
            }
         });
      }
      catch(Exception e)
      {
         logger.debug("Cannot start find script", e);
         onFindFailed(request);
      }
   }

   /**
    * Handle completed find request.
    */
   private void onFindCompleted(FindRequest request, boolean found)
   {
      if (isDisposed())
         return;
      findInProgress = false;
      if ((pendingFind == null) && (request.resultHandler != null))
         request.resultHandler.accept(found);
      drainFind();
   }

   /**
    * Handle failed find request. Unless replaced by a newer one, it is retried once, on next refresh or page load.
    */
   private void onFindFailed(FindRequest request)
   {
      if (isDisposed())
         return;
      findInProgress = false;
      if ((pendingFind == null) && !request.retried)
      {
         request.retried = true;
         pendingFind = request;
         refreshTimer.execute();
      }
      else
      {
         if ((pendingFind != null) && request.resets())
            pendingFind.resetFirst = true;
         drainFind();
      }
   }

   /**
    * Replace content (including all styling) with one from given source styled text control
    *
    * @param src source styled text control
    */
   public void replaceContent(StyledText src)
   {
      styleRanges = new TreeMap<>(src.styleRanges);
      lineOffsets = new ArrayList<>(src.lineOffsets);
      content = new StringBuilder(src.content);
      writePosition = src.writePosition;
      refreshContent = true;
      contentGeneration++;
      refreshTimer.execute();
   }

   /**
    * Scroll content to bottom
    */
   public void scrollToBottom()
   {
      forceScroll = true;
      refreshTimer.execute();
   }

   /**
    * @param listener
    */
   public void addLineStyleListener(LineStyleListener listener)
   {
      lineStyleListeners.add(listener);
   }

   /**
    * @param listener
    */
   public void removeLineStyleListener(LineStyleListener listener)
   {
      lineStyleListeners.remove(listener);
   }

   /**
    * @param line
    * @param lineStartPos
    */
   private void styleLine(String line, int lineStartPos)
   {
      StyleRange[] styles;
      if (lineStyler != null)
      {
         styles = callLineStyler(line);
      }
      else
      {
         LineStyleEvent e = new LineStyleEvent();
         e.lineText = line;
         for(LineStyleListener l : lineStyleListeners)
            l.lineGetStyle(e);
         styles = e.styles;
      }
      if (styles != null)
      {
         for(StyleRange r : styles)
         {
            r.start += lineStartPos;
            styleRanges.put(r.start, r);
         }
      }
   }

   /**
    * Get styles for given line from line styler. Colors in returned styles do not belong to the styler, because styles can be
    * used after styler disposal (when this widget's content was copied to another one).
    *
    * @param line text line
    * @return styles for the line or null
    */
   private StyleRange[] callLineStyler(String line)
   {
      if (line.isEmpty())
         return null;

      try
      {
         StyleRange[] styles = lineStyler.styleLine(line);
         if (styles != null)
         {
            for(StyleRange r : styles)
            {
               if (r.foreground != null)
                  r.foreground = lineStylerColors.create(r.foreground.getRGB());
               if (r.background != null)
                  r.background = lineStylerColors.create(r.background.getRGB());
            }
         }
         return styles;
      }
      catch(Exception e)
      {
         logger.error("Exception in line styler", e);
         return null;
      }
   }

   /**
    * Update line offsets starting at given position in text
    *
    * @param startPos start position
    */
   protected void updateLineOffsets(int startPos)
   {
      if ((startPos == 0) && lineOffsets.isEmpty())
         lineOffsets.add(startPos);

      int lineStartPos = startPos;
      char[] text = content.substring(startPos).toCharArray();
      for(int i = 0; i < text.length; i++)
      {
         if (text[i] == '\n')
         {
            lineStartPos = startPos + i + 1;
            lineOffsets.add(lineStartPos);
         }
      }
   }

   /**
    * Style lines starting at given position in text using line styler or registered line style listeners
    *
    * @param startPos start position
    */
   protected void fireLineStyleListeners(int startPos)
   {
      if ((lineStyler == null) && lineStyleListeners.isEmpty())
      {
         updateLineOffsets(startPos);
         return;
      }

      if ((startPos == 0) && lineOffsets.isEmpty())
         lineOffsets.add(startPos);

      StringBuilder line = new StringBuilder();
      int lineStartPos = startPos;
      char[] text = content.substring(startPos).toCharArray();
      for(int i = 0; i < text.length; i++)
      {
         if (text[i] == '\n')
         {
            styleLine(line.toString(), lineStartPos);
            lineStartPos = startPos + i + 1;
            lineOffsets.add(lineStartPos);
            line = new StringBuilder();
         }
         else if (text[i] != '\r')
         {
            line.append(text[i]);
         }
      }

      if (line.length() > 0)
      {
         styleLine(line.toString(), lineStartPos);
      }
   }

   /**
    * Get widget text.
    *
    * @return text from widget
    */
   public String getText()
   {
      return content.toString();
   }

   /**
    * Get number of lines
    *
    * @return number of lines
    */
   public int getLineCount()
   {
      return lineOffsets.size();
   }

   /**
    * Get offset of given line
    *
    * @param line
    * @return
    */
   public int getOffsetAtLine(int line)
   {
      return ((line >= 0) && (line < lineOffsets.size())) ? lineOffsets.get(line) : -1;
   }

   /**
    * Compatibility method, does nothing
    *
    * @param editable
    */
   public void setEditable(boolean editable)
   {
   }

   /**
    * @return the lineStyler
    */
   public LineStyler getLineStyler()
   {
      return lineStyler;
   }

   /**
    * @param lineStyler the lineStyler to set
    */
   public void setLineStyler(LineStyler lineStyler)
   {
      if (this.lineStyler == lineStyler)
         return;

      if (this.lineStyler != null)
         this.lineStyler.dispose();

      this.lineStyler = lineStyler;
   }
}
