<?xml version="1.0" encoding="UTF-8"?>
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:d="http://docbook.org/ns/docbook"
                xmlns:m="http://www.w3.org/1998/Math/MathML"
                exclude-result-prefixes="d m"
                version="1.0">

<!--
  dblatex maps DocBook programlisting and screen to the same listings
  environment. Add a real text label before each block so PDF and copied text
  distinguish input/code from output without relying on color or background.
-->
<xsl:include href="postgis-block-labels-common.xsl"/>
<!-- Keep straight quotes in monospace text in XeTeX manuals.
     dblatex enables TeX punctuation substitutions for all fonts. -->
<xsl:param name="xetex.font">
  <xsl:value-of select="concat('\setmainfont{',$body.font.family,'}&#10;')"/>
  <xsl:value-of select="concat('\setsansfont{',$sans.font.family,'}&#10;')"/>
  <xsl:value-of select="concat('\setmonofont[Mapping=]{',$monospace.font.family,'}&#10;')"/>
</xsl:param>

<xsl:param name="postgis.visual.manifest" select="''"/>

<!-- dblatex's MathML converter preserves display style but ignores mathsize;
     enlarge display equations for the printed manual as well as HTML. -->
<xsl:template match="m:math[@display='block']">
  <xsl:text>&#10;\[\Large </xsl:text>
  <xsl:apply-templates/>
  <xsl:text>\]&#10;</xsl:text>
</xsl:template>

<xsl:template name="postgis-dblatex-block-label">
  <xsl:param name="kind"/>
  <xsl:param name="geometry.as.text" select="false()"/>
  <xsl:text>&#10;\postgisblocklabel{</xsl:text>
  <xsl:call-template name="postgis-localized-block-label">
    <xsl:with-param name="kind" select="$kind"/>
  </xsl:call-template>
  <xsl:if test="$geometry.as.text">
    <xsl:text> -- </xsl:text>
    <xsl:call-template name="hyperlink.markup">
      <xsl:with-param name="linkend" select="'example-geometry-output'"/>
      <xsl:with-param name="text">
        <xsl:call-template name="postgis-localized-block-label">
          <xsl:with-param name="kind" select="'geometry-shown-as-text'"/>
        </xsl:call-template>
        <xsl:text> (</xsl:text>
        <xsl:apply-templates select="key('id', 'Geometry_Outputs')/*[self::d:title or self::title]/node()"/>
        <xsl:text>)</xsl:text>
      </xsl:with-param>
    </xsl:call-template>
  </xsl:if>
  <xsl:text>}&#10;</xsl:text>
</xsl:template>

<!-- WKT is safe as typewriter text, but commas need explicit break points. -->
<xsl:template name="postgis-dblatex-breakable-geometry">
  <xsl:param name="text"/>
  <xsl:choose>
    <xsl:when test="contains($text, ',')">
      <xsl:value-of select="substring-before($text, ',')"/>
      <xsl:text>,\allowbreak{}</xsl:text>
      <xsl:call-template name="postgis-dblatex-breakable-geometry">
        <xsl:with-param name="text" select="substring-after($text, ',')"/>
      </xsl:call-template>
    </xsl:when>
    <xsl:otherwise>
      <xsl:value-of select="$text"/>
    </xsl:otherwise>
  </xsl:choose>
</xsl:template>

<!-- Split only overlong source lines, at the last comma or space within the
     first 100 characters.  This keeps ordinary listings byte-for-byte stable
     while preventing TeX from measuring a huge unbreakable horizontal box. -->
<xsl:template name="postgis-dblatex-wrap-lines">
  <xsl:param name="text"/>
  <xsl:choose>
    <xsl:when test="contains($text, '&#10;')">
      <xsl:call-template name="postgis-dblatex-wrap-line">
        <xsl:with-param name="line" select="substring-before($text, '&#10;')"/>
      </xsl:call-template>
      <xsl:text>&#10;</xsl:text>
      <xsl:call-template name="postgis-dblatex-wrap-lines">
        <xsl:with-param name="text" select="substring-after($text, '&#10;')"/>
      </xsl:call-template>
    </xsl:when>
    <xsl:otherwise>
      <xsl:call-template name="postgis-dblatex-wrap-line">
        <xsl:with-param name="line" select="$text"/>
      </xsl:call-template>
    </xsl:otherwise>
  </xsl:choose>
</xsl:template>

<xsl:template name="postgis-dblatex-wrap-line">
  <xsl:param name="line"/>
  <xsl:choose>
    <xsl:when test="string-length($line) &gt; 100">
      <xsl:variable name="prefix" select="substring($line, 1, 100)"/>
      <xsl:variable name="cut">
        <xsl:call-template name="postgis-dblatex-last-break">
          <xsl:with-param name="text" select="$prefix"/>
          <xsl:with-param name="position" select="1"/>
          <xsl:with-param name="last" select="0"/>
        </xsl:call-template>
      </xsl:variable>
      <xsl:variable name="cut.position">
        <xsl:choose>
          <xsl:when test="number($cut) &gt; 0"><xsl:value-of select="$cut"/></xsl:when>
          <xsl:otherwise>100</xsl:otherwise>
        </xsl:choose>
      </xsl:variable>
      <xsl:value-of select="substring($line, 1, number($cut.position))"/>
      <xsl:text>&#10;</xsl:text>
      <xsl:call-template name="postgis-dblatex-wrap-line">
        <xsl:with-param name="line" select="substring($line, number($cut.position) + 1)"/>
      </xsl:call-template>
    </xsl:when>
    <xsl:otherwise><xsl:value-of select="$line"/></xsl:otherwise>
  </xsl:choose>
</xsl:template>

<xsl:template name="postgis-dblatex-last-break">
  <xsl:param name="text"/>
  <xsl:param name="position"/>
  <xsl:param name="last"/>
  <xsl:choose>
    <xsl:when test="$position &gt; string-length($text)"><xsl:value-of select="$last"/></xsl:when>
    <xsl:otherwise>
      <xsl:variable name="char" select="substring($text, $position, 1)"/>
      <xsl:call-template name="postgis-dblatex-last-break">
        <xsl:with-param name="text" select="$text"/>
        <xsl:with-param name="position" select="$position + 1"/>
        <xsl:with-param name="last" select="number($position * ($char = ' ' or $char = ',')) + number($last * not($char = ' ' or $char = ','))"/>
      </xsl:call-template>
    </xsl:otherwise>
  </xsl:choose>
</xsl:template>

<xsl:template match="d:programlisting|programlisting">
  <xsl:call-template name="postgis-dblatex-block-label">
    <xsl:with-param name="kind" select="'code'"/>
  </xsl:call-template>
  <xsl:variable name="listing">
    <xsl:apply-imports/>
  </xsl:variable>
  <xsl:call-template name="postgis-dblatex-wrap-lines">
    <xsl:with-param name="text" select="string($listing)"/>
  </xsl:call-template>
</xsl:template>

<xsl:template match="d:screen|screen">
	<xsl:variable name="role.tokens" select="concat(' ', normalize-space(@role), ' ')"/>
  <xsl:variable name="refentry.id"
                select="string((ancestor::d:refentry | ancestor::refentry)[1]/@xml:id)"/>
  <xsl:variable name="screen.ordinal">
    <xsl:choose>
      <xsl:when test="$refentry.id != ''">
        <xsl:value-of select="count(preceding::d:screen[(ancestor::d:refentry | ancestor::refentry)[1]/@xml:id = $refentry.id] | preceding::screen[(ancestor::d:refentry | ancestor::refentry)[1]/@xml:id = $refentry.id]) + 1"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:value-of select="count(preceding::d:screen[not(ancestor::d:refentry or ancestor::refentry)] | preceding::screen[not(ancestor::d:refentry or ancestor::refentry)]) + 1"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:variable>
  <xsl:variable name="manifest.visual"
                select="document($postgis.visual.manifest)/visual-examples/visual[@refentry = $refentry.id and @screen = string($screen.ordinal)]"/>
  <xsl:variable name="native.output"
                select="document($postgis.visual.manifest)/visual-examples/native-output[
                          @refentry = $refentry.id and
                          @screen = string($screen.ordinal) and
                          @format = 'hexewkb']"/>
	<!-- A figure is only emitted when the manifest actually holds an entry for
	     this block.  Examples skipped at build time (unavailable backend, or
	     the visual-skip role) never reach the manifest, and referencing their
	     SVG would break the PDF include.  The same test guards
	     visual.preferred so the text output is not dropped in favour of a
	     figure that was never built. -->
	<xsl:variable name="visual.id">
    <xsl:choose>
      <xsl:when test="$manifest.visual and contains($role.tokens, ' visual-primary ') and (@xml:id or @id)">
        <xsl:value-of select="(@xml:id | @id)[1]"/>
      </xsl:when>
      <xsl:otherwise><xsl:value-of select="$manifest.visual/@id"/></xsl:otherwise>
    </xsl:choose>
  </xsl:variable>
	<xsl:variable name="visual.preferred"
	              select="string($visual.id) != ''
	                      and not(contains($role.tokens, ' text-primary '))
	                      and $manifest.visual/@preferred = 'true'"/>
	<!--
	  HTML can keep a large WKT output collapsed next to its interactive figure.
	  In the non-interactive PDF the preferred figure carries the same geometry,
	  while typesetting very large WKT collections can exceed TeX dimensions.
	  Authors can retain text in PDF with role="text-primary".
	-->
	<xsl:if test="not($visual.preferred)">
	  <xsl:call-template name="postgis-dblatex-block-label">
	    <xsl:with-param name="kind" select="'output'"/>
	    <xsl:with-param name="geometry.as.text" select="$native.output or contains($role.tokens, ' geometry-as-text ')"/>
	  </xsl:call-template>
		<xsl:choose>
		  <xsl:when test="contains(., '┌') or contains(., '┐') or contains(., '└') or contains(., '┘') or contains(., '─') or contains(., '│')">
		    <xsl:text>&#10;\begingroup\lstset{basicstyle=\ttfamily\scriptsize}&#10;\begin{lstlisting}[language=text]&#10;</xsl:text>
		    <xsl:value-of select="translate(., '┌┐└┘├┤┬┴┼─│', '+++++++++-|')"/>
		    <xsl:text>&#10;\end{lstlisting}&#10;\endgroup&#10;</xsl:text>
		  </xsl:when>
		  <xsl:when test="(contains(@xml:id, 'st-buffer-example-') or contains(@id, 'st-buffer-example-')) and contains(., ',')">
		    <xsl:text>&#10;\begingroup\lstset{basicstyle=\ttfamily\scriptsize}&#10;</xsl:text>
		    <xsl:text>\noindent\ttfamily\scriptsize{}</xsl:text>
		    <xsl:call-template name="postgis-dblatex-breakable-geometry">
		      <xsl:with-param name="text" select="."/>
		    </xsl:call-template>
		    <xsl:text>\par&#10;</xsl:text>
		    <xsl:text>&#10;\endgroup&#10;</xsl:text>
		  </xsl:when>
		  <xsl:when test="contains($role.tokens, ' text-primary ') or string-length(normalize-space(.)) &gt; 600">
		    <xsl:text>&#10;\begingroup\lstset{basicstyle=\ttfamily\scriptsize}&#10;</xsl:text>
		    <xsl:variable name="output"><xsl:apply-imports/></xsl:variable>
		    <xsl:call-template name="postgis-dblatex-wrap-lines">
		      <xsl:with-param name="text" select="string($output)"/>
		    </xsl:call-template>
		    <xsl:text>&#10;\endgroup&#10;</xsl:text>
		  </xsl:when>
		  <xsl:otherwise>
		    <xsl:variable name="output"><xsl:apply-imports/></xsl:variable>
		    <xsl:call-template name="postgis-dblatex-wrap-lines">
		      <xsl:with-param name="text" select="string($output)"/>
		    </xsl:call-template>
		  </xsl:otherwise>
		</xsl:choose>
	</xsl:if>
	<xsl:if test="string($visual.id) != ''">
		<!-- Keep the visible Figure label attached to the generated image. -->
		<xsl:text>&#10;\par\noindent\begin{minipage}{\linewidth}&#10;</xsl:text>
		<xsl:call-template name="postgis-dblatex-block-label">
			<xsl:with-param name="kind" select="'figure'"/>
		</xsl:call-template>
		<xsl:text>&#10;\begin{center}\includegraphics[width=\linewidth,height=</xsl:text>
		<xsl:choose>
			<xsl:when test="$manifest.visual/@kind = 'image-output' and count($manifest.visual/layer) &gt; 4">0.70</xsl:when>
			<xsl:when test="$manifest.visual/@kind = 'image-output' and count($manifest.visual/layer) &gt; 1">0.58</xsl:when>
			<xsl:when test="$manifest.visual/@kind = 'image-output'">0.48</xsl:when>
			<xsl:when test="count($manifest.visual/layer[not(@frame = preceding-sibling::layer/@frame)]) &gt; 2">0.55</xsl:when>
			<xsl:otherwise>0.38</xsl:otherwise>
		</xsl:choose>
		<xsl:text>\textheight,keepaspectratio]{images/visual-examples/</xsl:text>
		<xsl:value-of select="$visual.id"/>
		<xsl:text>.png}\end{center}&#10;\end{minipage}\par&#10;</xsl:text>
	</xsl:if>
</xsl:template>

</xsl:stylesheet>
